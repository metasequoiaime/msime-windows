#include "IPC/ServerReplyAction.h"

#include <cstdint>
#include <iostream>

#define CHECK(expression)                                                                                              \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expression))                                                                                             \
        {                                                                                                              \
            std::cerr << #expression << " at " << __LINE__ << '\n';                                                    \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

using FanyImeServerReply::Action;
using FanyImeServerReply::Awaiting;
using FanyImeServerReply::Interpret;
namespace Type = FanyImeReplyType;

namespace
{
constexpr const wchar_t *kRestored = L"hao\t你\t你hao\t1";
} // namespace

int main()
{
    CHECK(Interpret(Awaiting::PunctuationCommit, Type::TransportUnavailable, L"", {false, true}).action ==
          Action::DeliveryAmbiguous);
    CHECK(Interpret(Awaiting::PunctuationCommit, Type::TransportUnavailable, L"").action == Action::TransportFailed);
    CHECK(Interpret(Awaiting::RetreatBackspace, Type::CompositionRestored, kRestored).action ==
          Action::RestoreComposition);
    CHECK(Interpret(Awaiting::RetreatBackspace, Type::Normal, L"").action == Action::FallBackKeepingRequest);
    CHECK(Interpret(Awaiting::RetreatBackspace, Type::Normal, L"", {true, false}).action ==
          Action::FallBackDroppingRequest);
    const auto restored = Interpret(Awaiting::SegmentBackspace, Type::CompositionRestored, kRestored);
    CHECK(restored.payload.remaining_raw == L"hao" && restored.payload.word == L"你" &&
          restored.payload.display_preedit == L"你hao" && restored.payload.caret == 1u);

    for (const Awaiting awaiting : {Awaiting::EscapeKeepingWord, Awaiting::HighlightOrCaret})
    {
        const Action unparsed = Interpret(awaiting, Type::CompositionRestored, L"garbage").action;
        CHECK(unparsed ==
              (awaiting == Awaiting::EscapeKeepingWord ? Action::FallBackDroppingRequest : Action::Nothing));
    }
    CHECK(Interpret(Awaiting::RetreatBackspace, Type::CompositionRestored, L"garbage").action ==
          Action::FallBackDroppingRequest);
    CHECK(Interpret(Awaiting::SegmentBackspace, Type::CompositionRestored, L"garbage").action ==
          Action::FallBackDroppingRequest);
    CHECK(Interpret(Awaiting::SegmentCaret, Type::CompositionRestored, L"a\tb\tc\tx").action ==
          Action::FallBackDroppingRequest);
    return 0;
}
