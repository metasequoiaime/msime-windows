#include "IME/ProcessElevation.h"

#include <cstdlib>
#include <iostream>

namespace
{
void Check(bool condition, const char *expression)
{
    if (!condition)
    {
        std::cerr << "CHECK failed: " << expression << "\n";
        std::exit(1);
    }
}
} // namespace

#define CHECK(expr) Check((expr), #expr)

int main()
{
    using MsimeProcessElevation::kHighIntegrityRid;
    using MsimeProcessElevation::ShouldTreatProcessAsElevated;

    // Fails closed if OpenProcessToken fails (e.g. restricted sandbox or denied access).
    CHECK(ShouldTreatProcessAsElevated(false, false, false, 0));
    CHECK(ShouldTreatProcessAsElevated(false, false, true, 0x00002000u));

    // UAC-elevated tokens are always treated as elevated regardless of integrity label.
    CHECK(ShouldTreatProcessAsElevated(true, true, true, 0x00002000u));
    CHECK(ShouldTreatProcessAsElevated(true, true, false, 0));

    // High and System integrity levels are treated as elevated even without TokenElevation.
    CHECK(ShouldTreatProcessAsElevated(true, false, true, kHighIntegrityRid));
    CHECK(ShouldTreatProcessAsElevated(true, false, true, 0x00004000u));

    // Medium, Low, and Untrusted non-elevated tokens are allowed to auto-launch the Server.
    CHECK(!ShouldTreatProcessAsElevated(true, false, true, 0x00002000u));
    CHECK(!ShouldTreatProcessAsElevated(true, false, true, 0x00001000u));
    CHECK(!ShouldTreatProcessAsElevated(true, false, false, 0));

#ifdef _WIN32
    // Live token query on the current test process must execute cleanly without crashing.
    (void)MsimeProcessElevation::IsCurrentProcessElevated();
#endif

    std::cout << "process_elevation tests passed\n";
    return 0;
}
