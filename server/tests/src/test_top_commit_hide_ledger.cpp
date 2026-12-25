#include "ipc/top_commit_hide_ledger.h"
#include "tests/includes/test_framework.h"

TEST_CASE(top_commit_hide_ledger_suppresses_exactly_one_hide_per_push)
{
    FanyImeIpc::TopCommitHideLedger ledger;
    REQUIRE(!ledger.Consume(0, 0, 0));
    REQUIRE(!ledger.Consume(7, 3, 100));

    ledger.Note(7, 3, 100);
    ledger.Note(7, 3, 200);
    REQUIRE(ledger.Consume(7, 3, 300));
    REQUIRE(ledger.Consume(7, 3, 300));
    REQUIRE(!ledger.Consume(7, 3, 300));
}

TEST_CASE(top_commit_hide_ledger_leaves_the_count_alone_for_another_client_or_activation)
{
    FanyImeIpc::TopCommitHideLedger ledger;
    ledger.Note(7, 3, 100);
    REQUIRE(!ledger.Consume(8, 3, 100));
    REQUIRE(!ledger.Consume(7, 4, 100));
    REQUIRE(ledger.Consume(7, 3, 100));
}

TEST_CASE(top_commit_hide_ledger_drops_earlier_pushes_when_the_client_or_activation_changes)
{
    FanyImeIpc::TopCommitHideLedger ledger;
    ledger.Note(7, 3, 100);
    ledger.Note(7, 3, 100);
    ledger.Note(7, 4, 100);
    REQUIRE(!ledger.Consume(7, 3, 100));
    REQUIRE(ledger.Consume(7, 4, 100));
    REQUIRE(!ledger.Consume(7, 4, 100));

    ledger.Note(7, 4, 100);
    ledger.Note(8, 4, 100);
    REQUIRE(!ledger.Consume(7, 4, 100));
    REQUIRE(ledger.Consume(8, 4, 100));
    REQUIRE(!ledger.Consume(8, 4, 100));
}

TEST_CASE(top_commit_hide_ledger_stops_suppressing_one_second_after_the_latest_push)
{
    FanyImeIpc::TopCommitHideLedger ledger;
    ledger.Note(7, 3, 5000);
    REQUIRE(ledger.Consume(7, 3, 6000));

    ledger.Note(7, 3, 5000);
    REQUIRE(!ledger.Consume(7, 3, 6001));
    REQUIRE(!ledger.Consume(7, 3, 5000));

    ledger.Note(7, 3, 5000);
    ledger.Note(7, 3, 5800);
    REQUIRE(ledger.Consume(7, 3, 6800));
    REQUIRE(!ledger.Consume(7, 3, 6801));
}
