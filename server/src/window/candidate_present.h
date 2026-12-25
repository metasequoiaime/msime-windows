#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <windows.h>

namespace FanyImeUi
{
struct CandidatePresentFailure
{
    const wchar_t *step;
    HRESULT error;
    // 画到一半出错而设备还在：交换链里仍有内容可呈现。
    bool drawError = false;
};

inline bool IsDeviceLostError(HRESULT error)
{
    return error == D2DERR_RECREATE_TARGET || error == DXGI_ERROR_DEVICE_REMOVED || error == DXGI_ERROR_DEVICE_RESET;
}

// tolerated 非空时，绘制出错但设备还在的帧照样呈现，错误记到 tolerated 里。
template <class Device, class Paint>
std::optional<CandidatePresentFailure> DrawCandidateFrame(Device &device, HWND hwnd, UINT width, UINT height,
                                                          Paint &&paint, CandidatePresentFailure *tolerated = nullptr)
{
    const auto fail = [&device](const wchar_t *step, HRESULT error, bool drawError = false) {
        device.DiscardTarget();
        return std::optional<CandidatePresentFailure>{{step, error, drawError}};
    };
    if (!device.EnsureForComposition(hwnd))
    {
        return fail(device.LastFailureWasResize() ? L"resize" : L"ensure-device", device.LastError());
    }
    if (!device.Resize(width, height))
    {
        return fail(L"resize", device.LastError());
    }
    device.BeginFrame();
    if (!device.BeginDraw())
    {
        return fail(L"begin-draw", device.LastError());
    }
    paint();
    if (const HRESULT hr = device.EndDraw(); FAILED(hr))
    {
        const bool drawError = !IsDeviceLostError(hr);
        if (!drawError || !tolerated)
        {
            return fail(L"end-draw", hr, drawError);
        }
        *tolerated = {L"end-draw", hr, true};
    }
    if (const HRESULT hr = device.Present(); FAILED(hr))
    {
        return fail(L"present", hr);
    }
    return std::nullopt;
}

inline constexpr std::array<UINT, 5> kCandidatePresentRetryDelaysMs{50, 200, 500, 1000, 2000};

class CandidatePresentRecovery
{
  public:
    class Host
    {
      public:
        virtual ~Host() = default;
        virtual bool shown() const = 0;
        virtual void withdraw() = 0;
        virtual void schedule_retry(UINT delayMs) = 0;
        virtual void cancel_retry() = 0;
        virtual void request_show() = 0;
    };

    explicit CandidatePresentRecovery(Host &host) : host_(host)
    {
    }

    // 画不全的帧是否该照样显示。一直画不全时宁可露出不完整的候选，也不能一直没有候选窗。组字结束不清零。
    bool ShowIncomplete() const
    {
        return drawErrors_ >= kCandidatePresentRetryDelaysMs.size();
    }

    // revealing：这一帧画成功后才会让候选窗露出来。
    void Failed(bool revealing, bool drawError = false)
    {
        if (!revealing && !host_.shown())
        {
            return;
        }
        if (drawError)
        {
            ++drawErrors_;
        }
        host_.withdraw();
        if (!pending_ && used_ < kCandidatePresentRetryDelaysMs.size())
        {
            pending_ = true;
            host_.schedule_retry(kCandidatePresentRetryDelaysMs[used_]);
        }
    }

    // clean 为 false 表示这一帧是带着绘制错误呈现的。
    void Succeeded(bool revealing, bool clean = true)
    {
        if (revealing || host_.shown())
        {
            Reset();
            if (clean)
            {
                drawErrors_ = 0;
            }
        }
    }

    void Reset()
    {
        if (pending_)
        {
            host_.cancel_retry();
            pending_ = false;
        }
        used_ = 0;
    }

    void RetryDue()
    {
        if (!pending_)
        {
            return;
        }
        pending_ = false;
        ++used_;
        host_.request_show();
    }

  private:
    Host &host_;
    std::size_t used_ = 0;
    std::size_t drawErrors_ = 0;
    bool pending_ = false;
};
} // namespace FanyImeUi
