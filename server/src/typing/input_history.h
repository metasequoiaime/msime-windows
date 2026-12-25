#pragma once

#include <cstdint>
#include <string>

namespace typing
{
class InputHistory
{
  public:
    bool OnFocus(std::uint64_t client_id, std::uint64_t activation_epoch, bool sensitive_field);
    bool Append(const std::string &committed_word);
    bool SensitiveField() const;
    const std::string &Text() const;

  private:
    std::string text_;
    // text_ 属于哪一次焦点会话。换了宿主进程（client_id）或焦点会话重新激活（activation_epoch）
    // 就清空，免得在一个应用里打的字被带进另一个应用的 AI 请求。
    std::uint64_t client_id_ = 0;
    std::uint64_t activation_epoch_ = 0;
    // 当前按键带 SensitiveField 标记（密码 / PIN 输入框）：不发 AI 请求，上屏也不进上下文。输入框端只在
    // AI 联想开着时打这个标记。
    bool sensitive_field_ = false;
};
} // namespace typing
