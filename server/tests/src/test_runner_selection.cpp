#include "tests/includes/test_framework.h"
#include "tests/includes/test_runner.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
struct Recorded
{
    int exitCode = 0;
    std::vector<std::string> ran;
    std::vector<std::string> lines;
};

Recorded RunWith(const std::vector<std::string> &names, const std::vector<std::string> &args)
{
    Recorded recorded;
    std::vector<test::TestCase> tests;
    for (const auto &name : names)
    {
        tests.push_back({name, [&recorded, name] { recorded.ran.push_back(name); }});
    }
    test::Reporter reporter;
    reporter.passed = [](const std::string &) {};
    reporter.failed = [](const std::string &, const std::string &) {};
    reporter.summary = [](std::size_t, std::size_t) {};
    reporter.line = [&recorded](const std::string &line) { recorded.lines.push_back(line); };
    recorded.exitCode = test::Run(tests, args, reporter);
    return recorded;
}

const std::vector<std::string> kNames = {"alpha_one", "beta_one", "alpha_two", "gamma", "beta_two", "delta", "epsilon"};
} // namespace

TEST_CASE(runner_filter_runs_only_names_containing_any_pattern)
{
    const auto recorded = RunWith(kNames, {"--filter", "alpha", "--filter", "gamma"});

    REQUIRE_EQ(recorded.exitCode, 0);
    REQUIRE((recorded.ran == std::vector<std::string>{"alpha_one", "alpha_two", "gamma"}));
}

TEST_CASE(runner_shards_cover_the_selection_exactly_once)
{
    for (const std::size_t count : {1u, 3u, 4u, 9u})
    {
        std::vector<std::string> combined;
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto recorded = RunWith(kNames, {"--shard", std::to_string(index) + "/" + std::to_string(count)});
            REQUIRE_EQ(recorded.exitCode, 0);
            combined.insert(combined.end(), recorded.ran.begin(), recorded.ran.end());
        }
        auto expected = kNames;
        std::sort(expected.begin(), expected.end());
        std::sort(combined.begin(), combined.end());
        REQUIRE(combined == expected);
    }
}

TEST_CASE(runner_fails_when_a_filter_matches_nothing)
{
    const auto recorded = RunWith(kNames, {"--filter", "alpha", "--filter", "no_such_test"});

    REQUIRE(recorded.exitCode != 0);
    REQUIRE(recorded.ran.empty());
}
