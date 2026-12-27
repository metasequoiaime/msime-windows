#include "tests/includes/test_framework.h"
#include "tests/includes/test_runner.h"
#include "tests/includes/unsynced_sqlite.h"

#include <cstdio>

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
    // Unbuffered, so a test that crashes the process still leaves the results before it.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (!test::UseUnsyncedSqlite())
    {
        std::printf("cannot register the test SQLite VFS\n");
        return 2;
    }
    test::Reporter reporter;
    reporter.passed = [](const std::string &name) { std::printf("[PASS] %s\n", name.c_str()); };
    reporter.failed = [](const std::string &name, const std::string &message) {
        std::printf("[FAIL] %s: %s\n", name.c_str(), message.c_str());
    };
    reporter.summary = [](std::size_t ran, std::size_t failures) {
        std::printf("%zu test(s) run, %zu failed\n", ran, failures);
    };
    reporter.line = [](const std::string &line) { std::printf("%s\n", line.c_str()); };
    return test::Run(test::registry(), {argv + 1, argv + argc}, reporter);
}
