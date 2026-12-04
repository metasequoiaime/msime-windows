#pragma once
#include "windows_ipc.h"
#include "quick_phrase_text.h"
#include <algorithm>
#include <string_view>

namespace QuickPhrasePipe
{
// Binary payload inside the existing reverse-pipe envelope. The final chunk length is implied by total and offset.
struct Frame
{
    uint64_t transfer;
    uint64_t focus;
    uint32_t total;
    uint32_t offset;
    char chunk[376];
};
static_assert(sizeof(Frame) == sizeof(FanyImeNamedpipeDataToTsf::candidate_string));
static_assert(sizeof(Frame) == sizeof(FanyImeNamedpipeDataToTsfWorkerThread::data));
static_assert(offsetof(Frame, chunk) == 24);

struct Ack
{
    uint64_t transfer;
    uint32_t next;
    uint32_t reserved;
};
static_assert(sizeof(Ack) == 16);
inline constexpr uint32_t ChunkBytes = sizeof(Frame::chunk);
inline constexpr uint32_t WindowBytes = 16 * ChunkBytes;
inline constexpr uint32_t TimeoutMs = 1500;

inline Frame Encode(std::string_view text, uint32_t offset, uint64_t transfer, uint64_t focus)
{
    Frame frame{};
    if (text.size() > QuickPhraseText::MaxBytes || offset >= text.size())
        return frame;
    frame.transfer = transfer;
    frame.focus = focus;
    frame.total = static_cast<uint32_t>(text.size());
    frame.offset = offset;
    text.copy(frame.chunk, ChunkBytes, offset);
    return frame;
}

enum class Result
{
    Invalid,
    More,
    AckWindow,
    Complete
};
class Receiver
{
  public:
    // Use one receiver per pipe registration. Only accept a new monotonically numbered transfer at offset zero.
    Result Append(const Frame &frame, uint64_t focus, uint64_t now)
    {
        if (!frame.transfer || !focus || frame.focus != focus || !frame.total ||
            frame.total > QuickPhraseText::MaxBytes || frame.offset >= frame.total)
            return Result::Invalid;
        if (frame.offset == 0)
        {
            if (frame.transfer <= transfer_)
                return Result::Invalid;
            transfer_ = frame.transfer;
            started_ = now;
            total_ = frame.total;
            bytes_.clear();
            bytes_.reserve(total_);
        }
        if (now - started_ >= TimeoutMs || frame.transfer != transfer_ || frame.total != total_ ||
            frame.offset != bytes_.size())
            return Result::Invalid;
        bytes_.append(frame.chunk, (std::min)(ChunkBytes, total_ - frame.offset));
        if (bytes_.size() == total_)
            return Result::Complete;
        return bytes_.size() % WindowBytes == 0 ? Result::AckWindow : Result::More;
    }
    Ack Acknowledge() const
    {
        return {transfer_, static_cast<uint32_t>(bytes_.size()), 0};
    }
    const std::string &Bytes() const
    {
        return bytes_;
    }

  private:
    uint64_t started_ = 0;
    uint64_t transfer_ = 0;
    uint32_t total_ = 0;
    std::string bytes_;
};
} // namespace QuickPhrasePipe
