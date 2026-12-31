#pragma once

#include "test_framework.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace test
{
struct Reporter
{
    std::function<void(const std::string &)> passed;
    std::function<void(const std::string &, const std::string &)> failed;
    std::function<void(std::size_t, std::size_t)> summary;
    std::function<void(const std::string &)> line;
};

struct RunOptions
{
    std::vector<std::string> filters;
    std::size_t shardIndex = 0;
    std::size_t shardCount = 1;
    std::size_t slowest = 0;
    bool list = false;
};

inline std::size_t ParseCount(const std::string &text)
{
    if (text.empty() || text.size() > 6 || text.find_first_not_of("0123456789") != std::string::npos)
    {
        throw std::invalid_argument("not a count: " + text);
    }
    return std::stoul(text);
}

inline RunOptions ParseRunOptions(const std::vector<std::string> &args)
{
    RunOptions options;
    for (std::size_t i = 0; i < args.size(); ++i)
    {
        const std::string &flag = args[i];
        if (flag == "--list")
        {
            options.list = true;
            continue;
        }
        if (flag != "--filter" && flag != "--shard" && flag != "--slowest")
        {
            throw std::invalid_argument("unknown argument: " + flag);
        }
        if (++i == args.size() || args[i].empty())
        {
            throw std::invalid_argument("missing value for " + flag);
        }
        const std::string &value = args[i];
        if (flag == "--filter")
        {
            options.filters.push_back(value);
        }
        else if (flag == "--slowest")
        {
            options.slowest = ParseCount(value);
        }
        else
        {
            const auto slash = value.find('/');
            if (slash == std::string::npos)
            {
                throw std::invalid_argument("--shard takes index/count: " + value);
            }
            options.shardIndex = ParseCount(value.substr(0, slash));
            options.shardCount = ParseCount(value.substr(slash + 1));
            if (options.shardIndex >= options.shardCount)
            {
                throw std::invalid_argument("--shard index must be below count: " + value);
            }
        }
    }
    return options;
}

inline std::vector<const TestCase *> SelectTests(const std::vector<TestCase> &tests, const RunOptions &options)
{
    const auto contains = [](const TestCase &test_case, const std::string &filter) {
        return test_case.name.find(filter) != std::string::npos;
    };
    for (const auto &filter : options.filters)
    {
        if (std::none_of(tests.begin(), tests.end(), [&](const TestCase &t) { return contains(t, filter); }))
        {
            throw std::invalid_argument("no test name contains: " + filter);
        }
    }
    std::vector<const TestCase *> selected;
    for (const auto &test_case : tests)
    {
        const bool wanted = options.filters.empty() ||
                            std::any_of(options.filters.begin(), options.filters.end(),
                                        [&](const std::string &filter) { return contains(test_case, filter); });
        if (wanted && std::hash<std::string>{}(test_case.name) % options.shardCount == options.shardIndex)
        {
            selected.push_back(&test_case);
        }
    }
    return selected;
}

inline int Run(const std::vector<TestCase> &tests, const std::vector<std::string> &args, const Reporter &reporter)
{
    RunOptions options;
    std::vector<const TestCase *> selected;
    try
    {
        if (tests.empty())
        {
            throw std::invalid_argument("no tests were registered");
        }
        options = ParseRunOptions(args);
        selected = SelectTests(tests, options);
    }
    catch (const std::invalid_argument &ex)
    {
        reporter.line(ex.what());
        return 2;
    }
    if (options.list)
    {
        for (const auto *test_case : selected)
        {
            reporter.line(test_case->name);
        }
        return 0;
    }
    std::vector<std::pair<long long, std::string>> timings;
    std::size_t failures = 0;
    for (const auto *selection : selected)
    {
        const TestCase &test_case = *selection;
        const auto start = std::chrono::steady_clock::now();
        try
        {
            test_case.fn();
            reporter.passed(test_case.name);
        }
        catch (const std::exception &ex)
        {
            ++failures;
            reporter.failed(test_case.name, ex.what());
        }
        catch (...)
        {
            ++failures;
            reporter.failed(test_case.name, "unknown exception");
        }
        const auto wall =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        timings.emplace_back(wall, test_case.name);
    }
    reporter.summary(selected.size(), failures);
    std::stable_sort(timings.begin(), timings.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (std::size_t i = 0; i < options.slowest && i < timings.size(); ++i)
    {
        reporter.line("[SLOW] " + std::to_string(timings[i].first) + " ms " + timings[i].second);
    }
    return failures == 0 ? 0 : 1;
}
} // namespace test
