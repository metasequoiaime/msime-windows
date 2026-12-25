#include "ai_assistant.h"
#include "ai_assistant_cache.h"
#include "ai_assistant_cache_key.h"
#include "ai_assistant_reply.h"
#include "ai_assistant_request.h"
#include "chat_completions.h"
#include "jev_client.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <Windows.h>
#include <fmt/format.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <spdlog/spdlog.h>
#include <thread>

namespace
{
constexpr auto kIdleDelay = std::chrono::milliseconds(650);
auto IdleDelay(const AiAssistant::Request &request)
{
    return request.config.provider == "jev" ? std::chrono::milliseconds(200) : kIdleDelay;
}
std::mutex g_mutex;
std::condition_variable g_cv;
std::thread g_worker;
std::atomic<bool> g_running{false};
std::atomic<uint64_t> g_generation{0};
AiAssistant::Request g_latest;
std::chrono::steady_clock::time_point g_last_input;
AiAssistant::ApplyCallback g_callback;
AiAssistant::detail::SuggestionCache g_candidate_cache;
#if defined(MSIME_AI_ASSISTANT_TEST)
// Tests set this hook before Start and clear it after Stop.
std::function<void(const std::string &)> g_after_fetch_hook;
std::function<void()> g_before_sleep_hook;
#endif

std::string Fetch(const AiAssistant::Request &request, uint64_t generation, Jev::Client &jev_client)
{
    const auto &config = request.config;
    const std::string token = AiAssistant::RequestToken(config.provider, config.token);
    // 自建或转发的选择器可以不要 Key（如 OpenCode Zen 的免费模型），Jev 的 Token 交给 Jev::Client 判断；
    // Ollama 这类本机服务本来就不鉴权，自定义接口的 Token 可选，ProviderRequiresToken 直接放行。
    const bool token_missing =
        token.empty() && config.provider != "jev" && AiAssistant::ProviderRequiresToken(config.provider);
    if (!config.enabled || token_missing || config.endpoint.empty() || config.model.empty() ||
        request.pinyin_segments.empty() || !g_running || g_generation.load() != generation)
    {
        (void)0;
        return {};
    }

    if (config.provider == "jev")
    {
        // A single candidate leaves nothing to choose; skip sending the context off-device.
        if (request.candidates.size() < 2)
            return {};
        try
        {
            const auto body =
                Jev::BuildRequest(config.model, request.context, request.pinyin_segments, request.candidates);
            const auto response = jev_client.Fetch(config.endpoint, config.token, body.dump(), [generation] {
                return !g_running || g_generation.load() != generation;
            });
            if (!g_running || g_generation.load() != generation)
                return {};
            return response ? Jev::ParseChoice(*response, request.candidates) : std::string{};
        }
        catch (const std::exception &)
        {
            return {};
        }
    }
    const nlohmann::json body = AiAssistant::detail::BuildRequestBody(request);
    const auto fetched = ChatCompletions::FetchContent(
        config.endpoint, token, body.dump(), AiAssistant::detail::RequestTimeoutMs(config),
        [generation] { return !g_running || g_generation.load() != generation; });
    if (!g_running || g_generation.load() != generation || fetched.failure == ChatCompletions::Failure::Cancelled)
        return {};
    if (!fetched.content)
    {
        // 联想失败不弹窗，但一定要留下可查的日志：以前这里什么都不记，用户反馈「不出候选」时
        // 只能靠抓包猜。内容里不含 Token 和请求体。
        spdlog::warn("AI 联想请求失败 model={} endpoint={} {}", config.model, config.endpoint,
                     ChatCompletions::DescribeFailure(fetched.failure, fetched.detail));
        return {};
    }

    auto reply = AiAssistant::detail::ParseSuggestion(*fetched.content);
    if (reply.candidate.empty())
    {
        // 回复格式不对和网络失败是两回事，前者要改提示词或换模型，后者要查地址和网络。
        spdlog::warn("AI 联想回复无法解析 model={} {}", config.model, AiAssistant::detail::DescribeReplyFailure(reply));
        return {};
    }
    if (!g_running || g_generation.load() != generation)
        return {};
    return reply.candidate;
}

// observed 从 Start 时的代数开始：上一轮 Stop 之前留下的输入不属于这个 Worker。
void WorkerLoop(uint64_t observed)
{
    Jev::Client jev_client;
    while (g_running)
    {
        std::unique_lock lock(g_mutex);
        g_cv.wait(lock, [&] {
            const bool wake = !g_running || g_generation.load() != observed;
#if defined(MSIME_AI_ASSISTANT_TEST)
            if (!wake && g_before_sleep_hook)
                g_before_sleep_hook();
#endif
            return wake;
        });
        if (!g_running)
            break;
        observed = g_generation.load();
        auto request = g_latest;
        const auto cached = g_candidate_cache.Find(AiAssistant::detail::BuildSuggestionCacheKey(request));
        if (!request.identity.empty() && cached.has_value())
        {
            const uint64_t cached_generation = observed;
            lock.unlock();
            (void)0;
            if (g_running && g_generation.load() == cached_generation && g_callback)
                g_callback(*cached, request.identity, cached_generation);
            continue;
        }
        auto target = g_last_input + IdleDelay(request);
        while (g_running &&
               g_cv.wait_until(lock, target, [&] { return !g_running || g_generation.load() != observed; }))
        {
            if (!g_running)
                return;
            observed = g_generation.load();
            request = g_latest;
            target = g_last_input + IdleDelay(request);
        }
        lock.unlock();
        if (request.identity.empty())
            continue;
        const std::string candidate = Fetch(request, observed, jev_client);
#if defined(MSIME_AI_ASSISTANT_TEST)
        if (g_after_fetch_hook)
            g_after_fetch_hook(candidate);
#endif
        if (!candidate.empty() && g_callback)
        {
            {
                // 过期的结果不进缓存。回调之后代数仍可能变化，消费方按 observed 自行过滤。
                std::lock_guard cache_lock(g_mutex);
                if (!g_running || g_generation.load() != observed)
                    continue;
                g_candidate_cache.Store(AiAssistant::detail::BuildSuggestionCacheKey(request), candidate);
            }
            (void)0;
            g_callback(candidate, request.identity, observed);
        }
    }
}
} // namespace

namespace AiAssistant
{
void Start(ApplyCallback callback)
{
    if (g_running)
        return;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    g_callback = std::move(callback);
    g_running = true;
    g_worker = std::thread(WorkerLoop, g_generation.load());
}
void Stop()
{
    if (!g_running)
        return;
    {
        std::lock_guard lock(g_mutex);
        g_running = false;
    }
    g_cv.notify_all();
    if (g_worker.joinable())
        g_worker.join();
    {
        std::lock_guard lock(g_mutex);
        g_latest = {};
        g_candidate_cache.Clear();
    }
    curl_global_cleanup();
}
void OnInputChanged(Request request, std::uint64_t generation)
{
    {
        std::lock_guard lock(g_mutex);
        g_latest = std::move(request);
        g_last_input = std::chrono::steady_clock::now();
        g_generation.store(generation);
        (void)0;
    }
    g_cv.notify_one();
}
#if defined(MSIME_AI_ASSISTANT_TEST)
namespace testing
{
void SetAfterFetchHook(std::function<void(const std::string &)> hook)
{
    g_after_fetch_hook = std::move(hook);
}
void SetBeforeSleepHook(std::function<void()> hook)
{
    g_before_sleep_hook = std::move(hook);
}
} // namespace testing
#endif
} // namespace AiAssistant
