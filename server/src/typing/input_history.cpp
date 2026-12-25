#include "typing/input_history.h"

#include "ipc/ai_context_policy.h"

#include <utility>

namespace typing
{
bool InputHistory::OnFocus(std::uint64_t client_id, std::uint64_t activation_epoch, bool sensitive_field)
{
    sensitive_field_ = sensitive_field;
    if (client_id == client_id_ && activation_epoch == activation_epoch_)
        return false;
    client_id_ = client_id;
    activation_epoch_ = activation_epoch;
    if (text_.empty())
        return false;
    text_.clear();
    return true;
}

bool InputHistory::Append(const std::string &committed_word)
{
    if (sensitive_field_)
        return false;
    text_ += committed_word;
    text_ = FanyImeIpc::TrimAiContextFront(std::move(text_));
    return true;
}

bool InputHistory::SensitiveField() const
{
    return sensitive_field_;
}

const std::string &InputHistory::Text() const
{
    return text_;
}
} // namespace typing
