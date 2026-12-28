#include "tests/includes/ai_generation.h"
#include "tests/includes/local_chat_server.h"
#include "tests/includes/test_framework.h"

#include "ai/ai_assistant.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace
{
// Stop 与 Start 之间代次也要继续往上走。
std::uint64_t &g_ai_generation = test::ai_generation;
using namespace std::chrono_literals;

struct AssistantScope
{
    ~AssistantScope()
    {
        AiAssistant::Stop();
    }
};

AiAssistant::Request OptionalTokenRequest(const std::string &endpoint, const std::string &provider,
                                          const std::string &token)
{
    AiAssistant::Request request;
    request.identity = "optional-token";
    request.pinyin_segments = {"ni"};
    request.config.enabled = true;
    request.config.provider = provider;
    request.config.token = token;
    request.config.endpoint = endpoint;
    request.config.model = "test-model";
    request.config.prompt = "test";
    return request;
}
} // namespace

TEST_CASE(ai_assistant_custom_provider_without_token_sends_no_authorization_header)
{
    test::LocalChatServer server;
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<std::string> candidates;
    AiAssistant::Start([&](const std::string &candidate, const std::string &, uint64_t) {
        {
            std::lock_guard lock(mutex);
            candidates.push_back(candidate);
        }
        cv.notify_all();
    });
    AssistantScope assistant;
    AiAssistant::OnInputChanged(OptionalTokenRequest(server.Endpoint(), "custom", ""), ++g_ai_generation);
    REQUIRE(server.WaitForRequests(1));
    const auto requests = server.Requests();
    REQUIRE(requests.size() == 1);
    REQUIRE(requests.front().method == "POST");
    REQUIRE(requests.front().path == "/v1/chat/completions");
    REQUIRE(!requests.front().HasHeader("Authorization"));
    std::unique_lock lock(mutex);
    REQUIRE(cv.wait_for(lock, 30s, [&] { return !candidates.empty(); }));
    REQUIRE_EQ(candidates.front(), std::string("local-candidate"));
}
