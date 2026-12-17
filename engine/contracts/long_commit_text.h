#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "ipc_protocol_limits.h"

// A commit reply whose text does not fit one ToTsf packet (long quick phrases).
// Shared by both endpoints; do not copy this implementation into a platform repo.
//
// Only a client that negotiated FanyImeProtocol::LongCommitText receives these
// frames. The Server writes every frame of one text back to back on the ToTsf
// pipe, in the same critical section, as the reply to the request that
// committed it, so no other reply can land between them and the pipe order
// keeps the text ahead of the replies to later keys. Every frame carries
// FanyImeReplyType::CommitLongText and the request id of that reply; the
// candidate_string of each frame is
//   flags, generation, base type, chunk..., NUL
// flags marks the first and last frame, generation is a non-zero value shared
// by all frames of one text, and base type is the reply type the assembled text
// stands for (Normal, CommitExactText or NormalVerbatim). The cap keeps a whole
// text below the ToTsf pipe buffer, so the burst never needs flow control.
namespace FanyImeLongCommitText
{
constexpr wchar_t kFlagFirst = 0x1;
constexpr wchar_t kFlagLast = 0x2;
constexpr std::size_t kPacketChars = FanyImePipeLimits::CandidateTextCapacity;
constexpr std::size_t kHeaderChars = 3;
constexpr std::size_t kMaxChunkChars = kPacketChars - kHeaderChars - 1;
// Longest stored quick phrase, in UTF-16 code units. The settings page and the
// importer enforce it.
constexpr std::size_t kMaxQuickPhraseChars = 4096;
// Longest text one long commit may carry: a quick phrase plus the creating-word
// prefix and punctuation a commit can add around it.
constexpr std::size_t kMaxTextChars = kMaxQuickPhraseChars + 256;
// Upper bound on frames per text; the ToTsf pipe buffer holds well over this.
constexpr std::size_t kMaxFrames = (kMaxTextChars + kMaxChunkChars - 1) / kMaxChunkChars;

// Reply types a long text may stand for. These are FanyImeReplyType::Normal,
// CommitExactText and NormalVerbatim; repeated here as plain values so this
// header does not depend on windows_ipc.h.
constexpr std::uint32_t kBaseNormal = 0;
constexpr std::uint32_t kBaseCommitExactText = 10;
constexpr std::uint32_t kBaseNormalVerbatim = 17;

inline bool IsBaseType(std::uint32_t type)
{
    return type == kBaseNormal || type == kBaseCommitExactText || type == kBaseNormalVerbatim;
}

// True when text has to travel as a long commit instead of a single reply.
inline bool NeedsLongCommit(const std::wstring &text)
{
    return text.size() > FanyImePipeLimits::CandidateTextMaxLength;
}

// Payloads (without the trailing NUL) for each frame, or nothing when the text
// is empty, too long, or the generation or base type is invalid.
inline std::vector<std::wstring> Encode(const std::wstring &text, wchar_t generation, std::uint32_t baseType)
{
    std::vector<std::wstring> frames;
    if (generation == 0 || !IsBaseType(baseType) || text.empty() || text.size() > kMaxTextChars ||
        text.find(L'\0') != std::wstring::npos)
    {
        return frames;
    }
    for (std::size_t offset = 0; offset < text.size();)
    {
        const std::size_t chunkLen = (std::min)(kMaxChunkChars, text.size() - offset);
        std::wstring frame(kHeaderChars, L'\0');
        wchar_t flags = 0;
        if (offset == 0)
            flags |= kFlagFirst;
        if (offset + chunkLen >= text.size())
            flags |= kFlagLast;
        frame[0] = flags;
        frame[1] = generation;
        frame[2] = static_cast<wchar_t>(baseType);
        frame.append(text, offset, chunkLen);
        frames.push_back(std::move(frame));
        offset += chunkLen;
    }
    return frames;
}

struct Frame
{
    bool valid = false;
    bool first = false;
    bool last = false;
    wchar_t generation = 0;
    std::uint32_t baseType = 0;
    std::wstring chunk;
};

inline Frame ParseFrame(const wchar_t *data, std::size_t n = kPacketChars)
{
    Frame frame;
    if (data == nullptr || n < kHeaderChars + 1)
        return frame;
    // The terminator has to sit inside the chunk: the flags of a middle frame
    // are 0, so a scan from the start would stop on the header.
    std::size_t terminator = n;
    for (std::size_t i = kHeaderChars; i < n; ++i)
    {
        if (data[i] == L'\0')
        {
            terminator = i;
            break;
        }
    }
    const wchar_t flags = data[0];
    const auto baseType = static_cast<std::uint32_t>(data[2]);
    if (terminator == n || terminator == kHeaderChars ||
        (flags & static_cast<wchar_t>(~(kFlagFirst | kFlagLast))) != 0 || data[1] == 0 || !IsBaseType(baseType))
    {
        return frame;
    }
    frame.valid = true;
    frame.first = (flags & kFlagFirst) != 0;
    frame.last = (flags & kFlagLast) != 0;
    frame.generation = data[1];
    frame.baseType = baseType;
    frame.chunk.assign(data + kHeaderChars, terminator - kHeaderChars);
    return frame;
}

// Receives the frames of one text in pipe order. Any frame that does not
// continue the text in progress is a protocol error: the pipe carries the whole
// burst contiguously, so the caller treats it like any other malformed reply.
class Assembler
{
  public:
    enum class Result
    {
        More,     // the frame was taken; the text continues in the next frame
        Complete, // the frame finished the text: read it with Take
        Invalid,  // protocol error; the assembler has been reset
    };

    Result Push(std::uint64_t requestId, const Frame &frame)
    {
        if (!frame.valid || frame.first == active_)
        {
            Reset();
            return Result::Invalid;
        }
        if (frame.first)
        {
            active_ = true;
            requestId_ = requestId;
            generation_ = frame.generation;
            baseType_ = frame.baseType;
            frames_ = 0;
            text_.clear();
        }
        else if (requestId != requestId_ || frame.generation != generation_ || frame.baseType != baseType_)
        {
            Reset();
            return Result::Invalid;
        }
        if (++frames_ > kMaxFrames || text_.size() + frame.chunk.size() > kMaxTextChars)
        {
            Reset();
            return Result::Invalid;
        }
        text_ += frame.chunk;
        if (!frame.last)
            return Result::More;
        active_ = false;
        return Result::Complete;
    }

    // True between the first frame and the last one of a text.
    bool InProgress() const
    {
        return active_;
    }

    std::uint64_t RequestId() const
    {
        return requestId_;
    }

    std::uint32_t BaseType() const
    {
        return baseType_;
    }

    // The completed text. Valid once, right after Push returned Complete.
    std::wstring Take()
    {
        std::wstring text;
        text.swap(text_);
        return text;
    }

    void Reset()
    {
        active_ = false;
        requestId_ = 0;
        generation_ = 0;
        baseType_ = 0;
        frames_ = 0;
        text_.clear();
    }

  private:
    bool active_ = false;
    std::uint64_t requestId_ = 0;
    wchar_t generation_ = 0;
    std::uint32_t baseType_ = 0;
    std::size_t frames_ = 0;
    std::wstring text_;
};
} // namespace FanyImeLongCommitText
