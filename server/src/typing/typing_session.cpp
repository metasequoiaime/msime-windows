#include "typing/typing_session.h"

#include "engine/contracts/windows_ipc.h"

#include <utility>

namespace typing
{
TypingSession &Session()
{
    static TypingSession session;
    return session;
}

Composition &TypingSession::composition()
{
    return composition_;
}

const Composition &TypingSession::composition() const
{
    return composition_;
}

CandidateList &TypingSession::candidate_list()
{
    return candidate_list_;
}

const CandidateList &TypingSession::candidate_list() const
{
    return candidate_list_;
}

Annotations &TypingSession::annotations()
{
    return annotations_;
}

LateResults &TypingSession::late_results()
{
    return late_results_;
}

EngineSessions &TypingSession::engine_sessions()
{
    return engine_sessions_;
}

InputHistory &TypingSession::input_history()
{
    return input_history_;
}

const std::shared_ptr<IInputSession> &TypingSession::Engine() const
{
    return engine_sessions_.Active();
}

bool TypingSession::english_input_mode() const
{
    return english_input_mode_;
}

void TypingSession::set_english_input_mode(bool enabled)
{
    english_input_mode_ = enabled;
}

bool TypingSession::ui_less() const
{
    return activate_ui_less_ || session_ui_less_;
}

void TypingSession::ApplyUiLessEvent(UINT event_type, UINT keycode, UINT modifiers_down)
{
    if (event_type == FanyImePipeEventType::ClientActivated)
    {
        activate_ui_less_ = (keycode != 0);
        session_ui_less_ = activate_ui_less_;
    }
    else if (FanyImePipeEventType::IsRouteDeactivation(event_type))
    {
        activate_ui_less_ = false;
        session_ui_less_ = false;
    }
    else if (event_type == FanyImePipeEventType::KeyEvent || event_type == FanyImePipeEventType::InputStateAction ||
             event_type == FanyImePipeEventType::ShowCandidateWnd ||
             event_type == FanyImePipeEventType::MoveCandidateWnd ||
             event_type == FanyImePipeEventType::HideCandidateWnd)
    {
        session_ui_less_ = activate_ui_less_ || ((modifiers_down & FanyImePipeFlags::UiLess) != 0);
    }
}

FanyImeTemporaryJapanese::Policy TypingSession::temporary_japanese_policy() const
{
    return temporary_japanese_policy_;
}

void TypingSession::set_temporary_japanese_policy(FanyImeTemporaryJapanese::Policy policy)
{
    temporary_japanese_policy_ = policy;
}

bool TypingSession::japanese_candidate_key() const
{
    return japanese_candidate_key_;
}

void TypingSession::set_japanese_candidate_key(bool routed)
{
    japanese_candidate_key_ = routed;
}

bool TypingSession::direct_end_trigger_request() const
{
    return direct_end_trigger_request_;
}

void TypingSession::set_direct_end_trigger_request(bool requested)
{
    direct_end_trigger_request_ = requested;
}

bool TypingSession::paging_helpcode_request() const
{
    return paging_helpcode_request_;
}

void TypingSession::set_paging_helpcode_request(bool requested)
{
    paging_helpcode_request_ = requested;
}

const std::wstring &TypingSession::show_request_pinyin() const
{
    return show_request_pinyin_;
}

void TypingSession::set_show_request_pinyin(std::wstring pinyin)
{
    show_request_pinyin_ = std::move(pinyin);
}
} // namespace typing
