#pragma once

#include <string>

enum class OfflineStep
{
    Dispatch,
    Swallow,
    Fail
};

template <class Function> struct OfflineRoute
{
    OfflineStep step;
    Function function;
};

template <class Function> OfflineRoute<Function> RouteOfflineKey(Function function, unsigned virtualKey)
{
    constexpr unsigned kBackspace = 0x08;
    constexpr unsigned kEscape = 0x1B;
    const auto dispatch = [](Function target) { return OfflineRoute<Function>{OfflineStep::Dispatch, target}; };

    switch (function)
    {
    // The English-candidate toggle cannot switch Server modes offline;
    // it only clears the local composition.
    case Function::FUNCTION_TOGGLE_ENGLISH_CANDIDATES:
        return dispatch(Function::FUNCTION_CANCEL);
    case Function::FUNCTION_LANGUAGE_SWITCH_MODE:
        return {OfflineStep::Fail, function};
    case Function::FUNCTION_TOGGLE_CHARACTER_SET:
    case Function::FUNCTION_MOVE_PAGE_UP:
    case Function::FUNCTION_MOVE_PAGE_DOWN:
    case Function::FUNCTION_MOVE_PAGE_TOP:
    case Function::FUNCTION_MOVE_PAGE_BOTTOM:
        return {OfflineStep::Swallow, function};
    // There is no candidate authority offline: keep what was typed.
    case Function::FUNCTION_CONVERT:
    case Function::FUNCTION_FINALIZE_CANDIDATELIST:
    case Function::FUNCTION_FINALIZE_CANDIDATELISTForVKReturn:
    case Function::FUNCTION_SELECT_BY_NUMBER:
    case Function::FUNCTION_PUNCTUATION:
        return dispatch(Function::FUNCTION_OFFLINE_COMMIT);
    case Function::FUNCTION_CANCEL:
        return dispatch(virtualKey == kBackspace ? Function::FUNCTION_BACKSPACE : function);
    case Function::FUNCTION_SERVER_CANDIDATE_KEY:
        if (virtualKey == kBackspace)
        {
            return dispatch(Function::FUNCTION_BACKSPACE);
        }
        return dispatch(virtualKey == kEscape ? Function::FUNCTION_FINALIZE_TEXTSTORE
                                              : Function::FUNCTION_OFFLINE_COMMIT);
    // Nothing can rewrite the spelling offline: Backspace deletes one
    // character, a paging helpcode letter is typed as itself, a guide key
    // commits the raw text like the other Server keys.
    case Function::FUNCTION_SERVER_COMPOSITION_REWRITE:
        if (virtualKey == kBackspace)
        {
            return dispatch(Function::FUNCTION_BACKSPACE);
        }
        return dispatch(virtualKey >= 'A' && virtualKey <= 'Z' ? Function::FUNCTION_INPUT
                                                               : Function::FUNCTION_OFFLINE_COMMIT);
    default:
        return dispatch(function);
    }
}

inline wchar_t OfflineTypedChar(wchar_t translated, unsigned modifiers)
{
    constexpr unsigned kCtrlOrAlt = 0b110;
    constexpr wchar_t kDeleteCharacter = 0x7F;
    const bool isText = translated >= L' ' && translated != kDeleteCharacter;
    return isText && (modifiers & kCtrlOrAlt) == 0 ? translated : L'\0';
}

inline std::wstring BuildOfflineCommitText(const std::wstring &creatingWordPrefix, const std::wstring &rawSpelling,
                                           wchar_t typed)
{
    std::wstring text = creatingWordPrefix + rawSpelling;
    if (typed != L'\0')
    {
        text.push_back(typed);
    }
    return text;
}
