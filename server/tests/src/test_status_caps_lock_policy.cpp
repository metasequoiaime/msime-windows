#include "ipc/status_caps_lock_policy.h"
#include "tests/includes/test_framework.h"

TEST_CASE(status_snapshot_reports_caps_lock_of_a_versioned_client)
{
    REQUIRE(FanyImeIpc::CapsLockFromStatusSnapshot(true, 1) == std::optional<bool>(true));
    REQUIRE(FanyImeIpc::CapsLockFromStatusSnapshot(true, 0) == std::optional<bool>(false));
}

TEST_CASE(status_snapshot_caps_lock_is_ignored_when_the_client_did_not_send_it)
{
    REQUIRE(!FanyImeIpc::CapsLockFromStatusSnapshot(false, 0).has_value());
    REQUIRE(!FanyImeIpc::CapsLockFromStatusSnapshot(false, 1).has_value());
    REQUIRE(!FanyImeIpc::CapsLockFromStatusSnapshot(true, 2).has_value());
}

TEST_CASE(stored_status_snapshot_cannot_bring_back_an_old_caps_lock_bit)
{
    REQUIRE_EQ(FanyImeIpc::WithCapsLockBit(0b1101, false), 0b0101);
    REQUIRE_EQ(FanyImeIpc::WithCapsLockBit(0b0110, true), 0b1110);
}
