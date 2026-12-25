#pragma once

#include "../../../engine/contracts/creating_word_payload.h"
#include "../../../engine/contracts/windows_ipc.h"

#include <cstdint>

namespace FanyImeServerReply
{
enum class Awaiting
{
    EscapeKeepingWord,
    UiLessPage,
    Preedit,
    RetreatBackspace,
    SegmentBackspace,
    SegmentCaret,
    HighlightOrCaret,
    PunctuationCommit,
};

enum class Action
{
    Nothing,
    RestoreComposition,
    MoveCaret,
    ApplyUiLessPage,
    ApplyPreedit,
    CommitExactText,
    CommitCandidate,
    CommitVerbatimCandidate,
    FallBackKeepingRequest,
    FallBackDroppingRequest,
    TransportFailed,
    DeliveryAmbiguous,
};

struct Context
{
    bool caretAtStart = false;
    bool requestDelivered = false;
};

struct Decision
{
    Action action = Action::Nothing;
    FanyImeCreatingWord::Payload payload;
};

inline Decision Interpret(Awaiting awaiting, std::uint32_t replyType, const wchar_t *replyText, Context context = {})
{
    namespace Type = FanyImeReplyType;
    Decision decision;
    const bool transportDown = replyType == Type::TransportUnavailable;
    const auto restored = [&] {
        return replyType == Type::CompositionRestored && FanyImeCreatingWord::Parse(replyText, decision.payload);
    };
    Action &action = decision.action;
    switch (awaiting)
    {
    case Awaiting::EscapeKeepingWord:
        action = restored() ? Action::RestoreComposition : Action::FallBackDroppingRequest;
        break;
    case Awaiting::UiLessPage:
        action = transportDown                          ? Action::TransportFailed
                 : replyType == Type::UiLessComposition ? Action::ApplyUiLessPage
                 : replyType == Type::Preedit           ? Action::ApplyPreedit
                                                        : Action::Nothing;
        break;
    case Awaiting::Preedit:
        action = transportDown                ? Action::TransportFailed
                 : replyType == Type::Preedit ? Action::ApplyPreedit
                                              : Action::Nothing;
        break;
    case Awaiting::RetreatBackspace:
        if (restored())
            action = Action::RestoreComposition;
        else if (!transportDown && (context.caretAtStart || replyType != Type::Normal))
            action = Action::FallBackDroppingRequest;
        else
            action = Action::FallBackKeepingRequest;
        break;
    case Awaiting::SegmentBackspace:
        action = restored() ? Action::RestoreComposition : Action::FallBackDroppingRequest;
        break;
    case Awaiting::SegmentCaret:
        action = restored() ? Action::MoveCaret : Action::FallBackDroppingRequest;
        break;
    case Awaiting::HighlightOrCaret:
        action = restored() ? Action::MoveCaret : Action::Nothing;
        break;
    case Awaiting::PunctuationCommit:
        if (transportDown)
            action = context.requestDelivered ? Action::DeliveryAmbiguous : Action::TransportFailed;
        else if (replyType == Type::CommitExactText)
            action = Action::CommitExactText;
        else if (replyType == Type::Normal)
            action = Action::CommitCandidate;
        else if (replyType == Type::NormalVerbatim)
            action = Action::CommitVerbatimCandidate;
        break;
    }
    return decision;
}
} // namespace FanyImeServerReply
