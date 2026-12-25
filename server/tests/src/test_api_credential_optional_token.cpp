#include "tests/includes/local_chat_server.h"
#include "tests/includes/test_framework.h"

#include "settings/api_credential_test.h"

#include <curl/curl.h>
#include <string>
#include <vector>

namespace
{
struct CurlScope
{
    CurlScope()
    {
        curl_global_init(CURL_GLOBAL_DEFAULT);
    }
    ~CurlScope()
    {
        curl_global_cleanup();
    }
};

ApiCredentialTest::Request MakeRequest(const std::string &service, const std::string &provider,
                                       const std::string &token, const std::string &endpoint)
{
    ApiCredentialTest::Request request;
    request.service = service;
    request.config = {{"provider", provider}, {"endpoint", endpoint}, {"token", token}, {"model", "m1"}};
    return request;
}
} // namespace

TEST_CASE(api_credential_chat_test_accepts_custom_provider_without_token)
{
    CurlScope curl;
    test::LocalChatServer server;
    const auto result = ApiCredentialTest::Run(MakeRequest("ai.assistant", "custom", "", server.Endpoint()));
    REQUIRE(result.ok);
    REQUIRE_EQ(result.message, std::string("连接成功，接口与模型配置有效。"));
    const auto requests = server.Requests();
    REQUIRE(requests.size() == 1);
    REQUIRE(requests.front().method == "POST");
    REQUIRE(requests.front().path == "/v1/chat/completions");
    REQUIRE(!requests.front().HasHeader("Authorization"));
}

TEST_CASE(api_credential_chat_test_rejects_placeholder_token_for_custom_provider)
{
    CurlScope curl;
    test::LocalChatServer server;
    const auto result =
        ApiCredentialTest::Run(MakeRequest("ai.assistant", "custom", "<YOUR_AI_TOKEN_CUSTOM>", server.Endpoint()));
    REQUIRE(!result.ok);
    REQUIRE_EQ(result.message, std::string("API Key 格式不对。"));
    REQUIRE(server.Requests().empty());
}

TEST_CASE(api_credential_fetch_models_lists_custom_provider_models_without_token)
{
    CurlScope curl;
    test::LocalChatServer server;
    const auto result = ApiCredentialTest::FetchModels(MakeRequest("ai.assistant", "custom", "", server.Endpoint()));
    REQUIRE(result.ok);
    REQUIRE(result.models == std::vector<std::string>{"m1"});
    const auto requests = server.Requests();
    REQUIRE(requests.size() == 1);
    REQUIRE(requests.front().method == "GET");
    REQUIRE(requests.front().path == "/v1/models");
    REQUIRE(!requests.front().HasHeader("Authorization"));
}
