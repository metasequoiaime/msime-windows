#include <fmt/core.h>
#include "tests/includes/test_framework.h"
#include "tests/includes/test_runner.h"
#include "tests/includes/unsynced_sqlite.h"

int RunModelPathBenchmark(int argc, char **argv);
int RunKeystrokeBenchmark(int argc, char **argv);

namespace test
{
std::vector<TestCase> &registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

Registrar::Registrar(const char *name, std::function<void()> fn)
{
    registry().push_back({name, std::move(fn)});
}
} // namespace test

int main(int argc, char **argv)
{
    if (argc > 1 && std::string(argv[1]) == "--benchmark-model-path")
    {
        return RunModelPathBenchmark(argc - 1, argv + 1);
    }
    if (argc > 1 && std::string(argv[1]) == "--benchmark-keystroke")
    {
        return RunKeystrokeBenchmark(argc - 1, argv + 1);
    }
    if (!test::UseUnsyncedSqlite())
    {
        fmt::print(stderr, "cannot register the test SQLite VFS\n");
        return 2;
    }
    test::Reporter reporter;
    reporter.passed = [](const std::string &name) { fmt::print("[PASS] {}\n", name); };
    reporter.failed = [](const std::string &name, const std::string &message) {
        fmt::print(stderr, "[FAIL] {}: {}\n", name, message);
    };
    reporter.summary = [](std::size_t ran, std::size_t failures) {
        if (failures > 0)
        {
            fmt::print(stderr, "{} test(s) failed\n", failures);
            return;
        }
        fmt::print("{} test(s) passed\n", ran);
    };
    reporter.line = [](const std::string &line) { fmt::print("{}\n", line); };
    return test::Run(test::registry(), {argv + 1, argv + argc}, reporter);
}
