#include "config/ime_config_change_tracker.h"
#include "tests/includes/test_config_fixture.h"
#include "tests/includes/test_framework.h"

#include <atomic>
#include <chrono>
#include <future>
#include <string>
#include <thread>
#include <vector>

namespace
{
std::string Mark(char letter, std::size_t length)
{
    return std::string(length, letter);
}

struct Variant
{
    char letter;
    std::size_t length;

    std::string Text() const
    {
        const std::string mark = Mark(letter, length);
        return "[appearance]\nfont = \"" + mark + "\"\nfallback_fonts = [\"" + mark +
               "\"]\n"
               "[ai_assistant]\nprovider = \"deepseek\"\ntoken_deepseek = \"tk-" +
               mark + "\"\nendpoint_deepseek = \"https://" + mark + "\"\nmodel_deepseek = \"m-" + mark +
               "\"\nprompt_custom_1 = \"p-" + mark + "\"\n";
    }

    bool IsFont(const std::string &font) const
    {
        return font == Mark(letter, length);
    }

    bool IsAi(const AiAssistantConfig &ai) const
    {
        const std::string mark = Mark(letter, length);
        const auto token = ai.tokens.find("deepseek");
        return ai.endpoint == "https://" + mark && ai.model == "m-" + mark && ai.token == "tk-" + mark &&
               ai.prompt == "p-" + mark && token != ai.tokens.end() && token->second == ai.token;
    }
};

constexpr Variant kShort{'a', 40};
constexpr Variant kLong{'b', 200};
} // namespace

TEST_CASE(a_setting_already_read_keeps_its_value_when_the_config_is_reloaded)
{
    test::IsolatedConfig config(L"snapshot-held");
    config.Load(kShort.Text());
    const auto &font = GetConfiguredCandidateFont();
    const auto &fallback = GetConfiguredCandidateFallbackFonts();
    const auto &ai = GetConfiguredAiAssistant();
    const auto translation = GetConfiguredTranslation();

    config.Load(kLong.Text());

    REQUIRE(kShort.IsFont(font));
    REQUIRE(fallback.size() == 1 && kShort.IsFont(fallback.front()));
    REQUIRE(kShort.IsAi(ai));
    REQUIRE_EQ(translation->ai.endpoint, "https://" + Mark('a', 40));
    REQUIRE(kLong.IsFont(GetConfiguredCandidateFont()));
    REQUIRE(kLong.IsAi(GetConfiguredAiAssistant()));
    config.Load("");
}

TEST_CASE(threads_reading_during_reloads_see_one_whole_config_or_the_other)
{
    test::IsolatedConfig config(L"snapshot-race");
    config.Load(kShort.Text());

    std::atomic<bool> stop{false};
    std::atomic<int> mixed{0};
    std::vector<std::thread> readers;
    for (int i = 0; i < 3; ++i)
    {
        readers.emplace_back([&] {
            while (!stop.load())
            {
                const std::string font = GetConfiguredCandidateFont();
                const std::vector<std::string> fallback = GetConfiguredCandidateFallbackFonts();
                const AiAssistantConfig ai = GetConfiguredAiAssistant();
                const std::string endpoint = GetConfiguredTranslation()->ai.endpoint;
                if (!(kShort.IsFont(font) || kLong.IsFont(font)) || fallback.size() != 1 ||
                    !(kShort.IsFont(fallback.front()) || kLong.IsFont(fallback.front())) ||
                    !(kShort.IsAi(ai) || kLong.IsAi(ai)) ||
                    (endpoint != "https://" + Mark('a', 40) && endpoint != "https://" + Mark('b', 200)))
                    ++mixed;
            }
        });
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    const auto hang_guard = deadline + std::chrono::seconds(30);
    int reloads = 0;
    const auto racing = [&](int i) {
        const auto now = std::chrono::steady_clock::now();
        return (i < 200 && now < deadline) || (reloads <= 10 && now < hang_guard);
    };
    for (int i = 0; racing(i); ++i)
    {
        const std::string text = (i % 2 == 0 ? kLong : kShort).Text();
        ime_config_detail::WriteFileBytes(config.File(), text);
        reloads += ReloadImeConfigIfChanged() ? 1 : 0;
    }
    stop = true;
    for (auto &reader : readers)
        reader.join();

    REQUIRE(reloads > 10);
    REQUIRE_EQ(mixed.load(), 0);
    config.Load("");
}

TEST_CASE(settings_changed_from_two_threads_at_once_are_all_kept)
{
    test::IsolatedConfig config(L"snapshot-writers");
    config.Load(kShort.Text());

    std::atomic<int> failures{0};
    const auto change = [&failures](bool (*set)(const std::string &), char letter) {
        for (std::size_t length = 1; length <= 40; ++length)
            failures += set(Mark(letter, length)) ? 0 : 1;
    };
    std::thread fonts(change, &SetConfiguredCandidateFont, 'c');
    std::thread english(change, &SetConfiguredCandidateEnglishFont, 'd');
    std::thread japanese(change, &SetConfiguredCandidateJapaneseFont, 'f');
    change(&SetConfiguredCandidateDefaultFont, 'e');
    fonts.join();
    english.join();
    japanese.join();

    REQUIRE_EQ(failures.load(), 0);
    for (int pass = 0; pass < 2; ++pass)
    {
        REQUIRE_EQ(GetConfiguredCandidateFont(), Mark('c', 40));
        REQUIRE_EQ(GetConfiguredCandidateEnglishFont(), Mark('d', 40));
        REQUIRE_EQ(GetConfiguredCandidateJapaneseFont(), Mark('f', 40));
        REQUIRE_EQ(GetConfiguredCandidateDefaultFont(), Mark('e', 40));
        config.Reload();
    }
    config.Load("");
}

TEST_CASE(a_poll_does_not_wait_for_an_edit_and_reports_it_next_time)
{
    test::IsolatedConfig config(L"snapshot-poll");
    config.Load(kShort.Text());
    ImeConfigChangeTracker<std::string> tracker;
    const auto poll = [&] { return tracker.Poll([] { return GetConfiguredCandidateFont(); }); };
    REQUIRE(!poll());
    REQUIRE(!tracker.LastPollMissed());

    ime_config_detail::WriteFileBytes(config.File(), kLong.Text());
    std::promise<bool> reported;
    auto report = reported.get_future();
    std::thread poller;
    bool answered = false;
    ime_config_detail::EditImeSettings([&](auto &) {
        poller = std::thread([&] { reported.set_value(poll().has_value()); });
        answered = report.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        return true;
    });
    poller.join();

    REQUIRE(answered);
    REQUIRE(!report.get());
    REQUIRE(tracker.LastPollMissed());
    const auto before = poll();
    REQUIRE(!tracker.LastPollMissed());
    REQUIRE(before && kShort.IsFont(*before));
    REQUIRE(kLong.IsFont(GetConfiguredCandidateFont()));
    config.Load("");
}
