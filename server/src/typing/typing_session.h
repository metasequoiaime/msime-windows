#pragma once

#include "engine/contracts/temporary_japanese_input.h"
#include "typing/annotations.h"
#include "typing/candidate_list.h"
#include "typing/composition.h"
#include "typing/engine_sessions.h"
#include "typing/input_history.h"
#include "typing/late_results.h"

#include <windows.h>

#include <memory>
#include <string>

namespace typing
{
class TypingSession
{
  public:
    TypingSession() = default;
    TypingSession(const TypingSession &) = delete;
    TypingSession &operator=(const TypingSession &) = delete;

    Composition &composition();
    const Composition &composition() const;
    CandidateList &candidate_list();
    const CandidateList &candidate_list() const;
    Annotations &annotations();
    LateResults &late_results();
    EngineSessions &engine_sessions();
    InputHistory &input_history();
    const std::shared_ptr<IInputSession> &Engine() const;

    bool english_input_mode() const;
    void set_english_input_mode(bool enabled);

    bool ui_less() const;
    void ApplyUiLessEvent(UINT event_type, UINT keycode, UINT modifiers_down);

    FanyImeTemporaryJapanese::Policy temporary_japanese_policy() const;
    void set_temporary_japanese_policy(FanyImeTemporaryJapanese::Policy policy);
    bool japanese_candidate_key() const;
    void set_japanese_candidate_key(bool routed);
    bool direct_end_trigger_request() const;
    void set_direct_end_trigger_request(bool requested);
    bool paging_helpcode_request() const;
    void set_paging_helpcode_request(bool requested);
    const std::wstring &show_request_pinyin() const;
    void set_show_request_pinyin(std::wstring pinyin);

  private:
    Composition composition_;
    CandidateList candidate_list_;
    Annotations annotations_;
    LateResults late_results_;
    EngineSessions engine_sessions_;
    InputHistory input_history_;
    bool english_input_mode_ = false;
    bool activate_ui_less_ = false;
    bool session_ui_less_ = false;
    FanyImeTemporaryJapanese::Policy temporary_japanese_policy_ = 0;
    bool japanese_candidate_key_ = false;
    bool direct_end_trigger_request_ = false;
    bool paging_helpcode_request_ = false;
    std::wstring show_request_pinyin_;
};

TypingSession &Session();
} // namespace typing
