#include "api_credential_test.h"
#include "msime_i18n/i18n.h"
#include "ai/ai_assistant_reply.h"
#include "ai/chat_completions.h"
#include "ai/jev_client.h"
#include "api_credential_test_request.h"

#include "cloud/ai_translation.h"
#include "cloud/aliyun_mt.h"
#include "cloud/custom_translation.h"
#include "cloud/bilibili_translation.h"
#include "cloud/niutrans_translation.h"
#include "cloud/tencent_tmt.h"
#include "cloud/translation_gloss.h"
#include "config/ai_provider.h"
#include "config/ime_config.h"
#include "voice-input/doubao_asr_client.h"
#include "voice-input/voice_providers.h"
#include "utils/network_proxy.h"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <vector>

namespace ApiCredentialTest
{
namespace
{
constexpr long kConnectTimeoutMs = 5000;
constexpr long kRequestTimeoutMs = 15000;
constexpr std::size_t kMaxResponseBytes = 256 * 1024;
// OpenRouter 等聚合服务的 /models 带描述和价格，能到数 MB。
constexpr std::size_t kMaxModelListBytes = 16 * 1024 * 1024;

struct HttpResponse
{
    CURLcode code = CURLE_FAILED_INIT;
    long status = 0;
    std::string body;
    std::string error;
    std::size_t max_bytes = kMaxResponseBytes;
};

std::string Value(const ApiCredentialTest::Request &request, const char *key)
{
    const auto found = request.config.find(key);
    return found == request.config.end() ? std::string{} : CloudTranslation::TrimSecret(found->second);
}

size_t WriteResponse(char *data, size_t size, size_t count, void *user)
{
    const size_t bytes = size * count;
    auto *response = static_cast<HttpResponse *>(user);
    if (bytes > response->max_bytes - (std::min)(response->body.size(), response->max_bytes))
        return 0;
    response->body.append(data, bytes);
    return bytes;
}

void InitCurl()
{
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

bool IsHttpEndpoint(const std::string &endpoint)
{
    return endpoint.rfind("https://", 0) == 0 || endpoint.rfind("http://", 0) == 0;
}

std::string ErrorDetail(const HttpResponse &response)
{
    if (response.code != CURLE_OK)
        return response.error.empty() ? curl_easy_strerror(response.code) : response.error;
    try
    {
        const auto root = nlohmann::json::parse(response.body);
        if (root.contains("error"))
        {
            const auto &error = root.at("error");
            if (error.is_object() && error.contains("message") && error.at("message").is_string())
                return error.at("message").get<std::string>();
            if (error.is_string())
                return error.get<std::string>();
        }
        if (root.contains("message") && root.at("message").is_string())
            return root.at("message").get<std::string>();
        if (root.contains("errorMsg") && root.at("errorMsg").is_string())
            return root.at("errorMsg").get<std::string>();
    }
    catch (...)
    {
    }
    return "HTTP " + std::to_string(response.status);
}

// payload 为空指针时发 GET，否则以 JSON body 发 POST。
HttpResponse PerformJsonRequest(const std::string &endpoint, const std::string &token, const std::string *payload,
                                std::size_t max_bytes = kMaxResponseBytes)
{
    InitCurl();
    HttpResponse response;
    response.max_bytes = max_bytes;
    CURL *curl = curl_easy_init();
    if (!curl)
        return response;
    char error[CURL_ERROR_SIZE] = {};
    curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, payload ? "Content-Type: application/json" : "Accept: application/json");
    const std::string authorization = AiAssistant::AuthorizationHeader(token);
    if (!authorization.empty())
        headers = curl_slist_append(headers, authorization.c_str());
    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    NetworkProxy::ApplyToCurl(curl);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    if (payload)
    {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload->c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload->size()));
    }
    else
    {
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteResponse);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, kConnectTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, kRequestTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    response.code = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
    response.error = error;
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return response;
}

// 由 Chat Completions / 语音转写地址或 base URL 推出 OpenAI 兼容的 /models 地址。
// 查询串（如 Azure 的 api-version）原样保留，只改写路径部分。
std::string ModelListEndpoint(const std::string &endpoint)
{
    const std::size_t query_at = endpoint.find_first_of("?#");
    std::string path = endpoint.substr(0, query_at);
    const std::string query = query_at == std::string::npos ? std::string() : endpoint.substr(query_at);
    while (!path.empty() && path.back() == '/')
        path.pop_back();
    const auto ends_with = [&path](std::string_view suffix) {
        return path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    // MiniMax 的转写接口是 /v1/speech_to_text，其余转写服务都是 OpenAI 的 /audio/transcriptions。
    for (const std::string_view suffix : {"/chat/completions", "/audio/transcriptions", "/speech_to_text"})
    {
        if (ends_with(suffix))
        {
            path.resize(path.size() - suffix.size());
            break;
        }
    }
    if (!ends_with("/models"))
        path += "/models";
    return path + query;
}

// AI 联想与候选词翻译复用的接口探测。测试发什么，正式请求就发什么，失败原因也原样透出，
// 不再把网络错误、鉴权失败和回复格式问题折叠成一句「测试失败」。
// 这里已经在外层匿名命名空间里，不能再套 namespace ApiCredentialTest，否则本地的
// Result / Request 会被解析成那个内层命名空间里并不存在的类型。
AiAssistantConfig ChatProbeConfig(const ApiCredentialTest::Request &request)
{
    AiAssistantConfig config;
    config.provider = Value(request, "provider");
    config.endpoint = Value(request, "endpoint");
    config.token = Value(request, "token");
    config.model = Value(request, "model");
    // 这几项以前在链路上被整条丢掉，探测于是按结构体默认值发请求，测的东西和用户配的不是一回事。
    // 空着说明是只发四个字段的旧客户端，保留默认值即可。
    const std::string json_mode = Value(request, "json_mode");
    if (!json_mode.empty())
        config.json_mode = ChatCompletions::NormalizeJsonMode(json_mode);
    const std::string thinking = Value(request, "thinking");
    if (!thinking.empty())
        config.thinking = thinking;
    const std::string prompt = Value(request, "prompt");
    if (!prompt.empty())
        config.prompt = prompt;
    if (const std::string limit = Value(request, "candidate_limit"); !limit.empty())
    {
        const int parsed = std::atoi(limit.c_str());
        if (parsed >= 1 && parsed <= 10)
            config.candidate_limit = parsed;
    }
    return config;
}

ApiCredentialTest::Result TestChatOnce(const std::string &provider, const ApiCredentialTest::Request &request)
{
    const std::string endpoint = Value(request, "endpoint");
    const std::string model = Value(request, "model");
    const std::string request_token = AiAssistant::RequestToken(provider, Value(request, "token"));
    if (provider == "jev")
    {
        if (model.empty())
            return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_01da7453)};
        if (!request_token.empty() && !CloudTranslation::IsUsableSecret(request_token))
            return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9bd033c5)};
        InitCurl();
        const std::vector<std::string> candidates{msime::i18n::tr(msime::i18n::StringId::backend_cred_s_ea3759c8),
                                                  msime::i18n::tr(msime::i18n::StringId::backend_cred_s_b27b76aa)};
        const auto body = Jev::BuildRequest(model, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_60cdfe8b),
                                            {"shi", "shi"}, candidates);
        const auto response = Jev::Fetch(endpoint, request_token, body.dump());
        if (response && !Jev::ParseChoice(*response, candidates).empty())
            return {true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_d43ea168)};
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_046e485e)};
    }
    if (AiAssistant::ProviderUsesToken(provider) && !CloudTranslation::IsUsableSecret(request_token))
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_63e1ba37)};
    if (!IsHttpEndpoint(endpoint))
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_28e88cb8)};
    if (model.empty())
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_e45f59b6)};

    const AiAssistantConfig config = ChatProbeConfig(request);
    const auto fetched = ChatCompletions::FetchContent(
        endpoint, request_token, ApiCredentialTest::detail::BuildChatProbeRequestBody(config).dump(),
        ApiCredentialTest::detail::ChatProbeTimeoutMs(config));
    if (!fetched.content)
    {
        // 提示里带上具体原因。用户反馈本地服务报错时，这一句就是全部线索。
        return {false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9b3fa75c)) +
                           ChatCompletions::DescribeFailure(fetched.failure, fetched.detail)};
    }
    // 请求现在就是真实联想请求，按 candidates 验收才站得住：200 只说明连得上，
    // 模型答的不是 JSON 的话正式使用同样出不了候选，这里提前暴露出来。
    {
        const auto reply = AiAssistant::detail::ParseSuggestion(*fetched.content);
        if (reply.candidate.empty())
            return {false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_636986d4)) +
                               AiAssistant::detail::DescribeReplyFailure(reply)};
    }
    return {true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_b7a321a6)};
}

ApiCredentialTest::Result TestPolish(const ApiCredentialTest::Request &request)
{
    const std::string provider = Value(request, "provider");
    const std::string token = AiAssistant::RequestToken(provider, Value(request, "token"));
    const std::string endpoint = Value(request, "endpoint");
    if (provider == "jev")
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_f84edb56)};
    if (AiAssistant::ProviderUsesToken(provider) && !CloudTranslation::IsUsableSecret(token))
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_63e1ba37)};
    if (!IsHttpEndpoint(endpoint))
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_28e88cb8)};

    // 润色的真实请求只有 system 与 user 两条消息、不带 response_format，回复按纯文本解析。
    // 探测过去和联想共用 TestChat，被要求返回 candidates JSON，对纯文本服务是必然误报
    // （issue #1265）。这里按真实请求的形状发、按纯文本验收；提示词走与正式润色同一个
    // ResolvePolishSystemPrompt，用户换预设或自定义提示词后测的也是那一份。
    VoiceInputConfig config;
    config.polish_provider = provider;
    config.polish_endpoint = endpoint;
    config.polish_model = Value(request, "model");
    config.polish_prompt = Value(request, "polish_prompt");
    config.polish_prompt_id = Value(request, "polish_prompt_id");
    config.polish_prompt_custom_1 = Value(request, "polish_prompt_custom_1");
    config.polish_prompt_custom_2 = Value(request, "polish_prompt_custom_2");
    config.polish_prompt_custom_3 = Value(request, "polish_prompt_custom_3");
    config.polish_thinking = Value(request, "polish_thinking");
    const std::string model = VoiceInput::ResolvePolishModel(config);
    if (model.empty())
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_e45f59b6)};
    const std::string prompt = VoiceInput::ResolvePolishSystemPrompt(config);

    const nlohmann::json body =
        ApiCredentialTest::detail::BuildPolishProbeRequestBody(model, prompt, provider, endpoint, config);
    const auto fetched = ChatCompletions::FetchContent(endpoint, token, body.dump(),
                                                       ApiCredentialTest::detail::PolishProbeTimeoutMs(config));
    if (!fetched.content)
        return {false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9b3fa75c)) +
                           ChatCompletions::DescribeFailure(fetched.failure, fetched.detail)};
    if (ApiCredentialTest::detail::ParsePolishedText(*fetched.content).empty())
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_851bc9fe)};
    return {true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_b7a321a6)};
}

ApiCredentialTest::Result TestTranslationOnce(const ApiCredentialTest::Request &request)
{
    // 页面把当前生效的服务商、地址、Token 与模型原样传上来，测的就是用户眼前这一份。
    // 字段全空说明是只发 service 的旧客户端，才回落到已保存的配置。
    const auto configured = GetConfiguredTranslation();
    const auto config =
        Value(request, "provider").empty() && Value(request, "endpoint").empty() && Value(request, "token").empty() &&
                Value(request, "model").empty()
            ? AiTranslation::FromConfiguredTranslation(*configured)
            : AiTranslation::FromFields(Value(request, "provider"), Value(request, "endpoint"), Value(request, "token"),
                                        Value(request, "model"), Value(request, "json_mode"));
    if (!AiTranslation::IsUsableConfig(config))
    {
        if (config.provider == "jev")
            return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_d224fd56)};
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_6dc39949)};
    }
    std::string failure;
    const auto translated = AiTranslation::TextTranslateBatch(
        config, {msime::i18n::tr(msime::i18n::StringId::backend_cred_s_0b5d7ed5)}, "zh", "en", &failure);
    if (!translated.empty() && !translated.front().empty())
        return {true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_45e0faf6)};
    return {false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9b3fa75c)) +
                       (failure.empty() ? std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_b10e261a))
                                        : failure)};
}

ApiCredentialTest::Result TestChat(const ApiCredentialTest::Request &request)
{
    return TestChatOnce(Value(request, "provider"), request);
}

void AppendLe16(std::vector<unsigned char> &out, std::uint16_t value)
{
    out.push_back(static_cast<unsigned char>(value));
    out.push_back(static_cast<unsigned char>(value >> 8));
}

void AppendLe32(std::vector<unsigned char> &out, std::uint32_t value)
{
    AppendLe16(out, static_cast<std::uint16_t>(value));
    AppendLe16(out, static_cast<std::uint16_t>(value >> 16));
}

std::vector<unsigned char> SilentWav()
{
    constexpr std::uint32_t sample_rate = 16000;
    constexpr std::uint32_t data_size = sample_rate * 2;
    std::vector<unsigned char> wav;
    wav.reserve(44 + data_size);
    wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
    AppendLe32(wav, 36 + data_size);
    wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    AppendLe32(wav, 16);
    AppendLe16(wav, 1);
    AppendLe16(wav, 1);
    AppendLe32(wav, sample_rate);
    AppendLe32(wav, sample_rate * 2);
    AppendLe16(wav, 2);
    AppendLe16(wav, 16);
    wav.insert(wav.end(), {'d', 'a', 't', 'a'});
    AppendLe32(wav, data_size);
    wav.resize(44 + data_size, 0);
    return wav;
}

ApiCredentialTest::Result TestBatchAsr(const ApiCredentialTest::Request &request)
{
    const std::string token = Value(request, "token");
    const std::string endpoint = Value(request, "endpoint");
    const std::string model = Value(request, "model");
    if (!CloudTranslation::IsUsableSecret(token))
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_63e1ba37)};
    if (!IsHttpEndpoint(endpoint) || model.empty())
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_afc3cf8a)};

    InitCurl();
    HttpResponse response;
    CURL *curl = curl_easy_init();
    if (!curl)
        return {false, msime::i18n::tr(msime::i18n::StringId::voice_s_b8a71f39)};
    char error[CURL_ERROR_SIZE] = {};
    const auto wav = SilentWav();
    curl_mime *mime = curl_mime_init(curl);
    curl_mimepart *file = curl_mime_addpart(mime);
    curl_mime_name(file, "file");
    curl_mime_filename(file, "credential-test.wav");
    curl_mime_type(file, "audio/wav");
    curl_mime_data(file, reinterpret_cast<const char *>(wav.data()), wav.size());
    curl_mimepart *model_part = curl_mime_addpart(mime);
    curl_mime_name(model_part, "model");
    curl_mime_data(model_part, model.c_str(), CURL_ZERO_TERMINATED);
    curl_slist *headers = nullptr;
    const std::string authorization = "Authorization: Bearer " + token;
    headers = curl_slist_append(headers, authorization.c_str());
    headers = curl_slist_append(headers, "Expect:");
    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    NetworkProxy::ApplyToCurl(curl);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteResponse);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, kConnectTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, kRequestTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    response.code = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
    response.error = error;
    curl_slist_free_all(headers);
    curl_mime_free(mime);
    curl_easy_cleanup(curl);
    if (response.code == CURLE_OK && response.status >= 200 && response.status < 300)
        return {true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_b7a321a6)};
    return {false,
            std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9b3fa75c)) + ErrorDetail(response)};
}

ApiCredentialTest::Result TestTranslation(const ApiCredentialTest::Request &request)
{
    std::vector<std::string> translated;
    if (request.service == "translation.tencent")
    {
        const TencentTmt::Credentials credentials{Value(request, "secretId"), Value(request, "secretKey"),
                                                  "ap-guangzhou"};
        if (!CloudTranslation::IsUsableSecret(credentials.secret_id) ||
            !CloudTranslation::IsUsableSecret(credentials.secret_key))
            return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9b2bab24)};
        translated = TencentTmt::TextTranslateBatch(
            credentials, {msime::i18n::tr(msime::i18n::StringId::backend_cred_s_0b5d7ed5)}, "zh", "en");
    }
    else if (request.service == "translation.aliyun")
    {
        const AliyunMt::Credentials credentials{Value(request, "accessKeyId"), Value(request, "accessKeySecret")};
        if (!AliyunMt::IsUsableCredentials(credentials))
            return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9bfbb689)};
        translated = AliyunMt::TextTranslateBatch(
            credentials, {msime::i18n::tr(msime::i18n::StringId::backend_cred_s_0b5d7ed5)}, "zh", "en");
    }
    else if (request.service == "translation.bilibili")
    {
        const BilibiliTranslation::Config config{BilibiliTranslation::NormalizeModel(Value(request, "model"))};
        std::string detail;
        translated = BilibiliTranslation::TextTranslateBatch(
            config, {msime::i18n::tr(msime::i18n::StringId::backend_cred_s_0b5d7ed5)}, "zh", "en", &detail);
        if (translated.empty() || translated.front().empty())
            return {false,
                    std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9b3fa75c)) +
                        (detail.empty() ? std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_940c5268))
                                        : detail)};
    }
    else if (request.service == "translation.niutrans")
    {
        const NiuTransTranslation::Config config{Value(request, "appId"), Value(request, "apiKey")};
        if (!NiuTransTranslation::IsUsableConfig(config))
            return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_6e7cc94f)};
        translated = NiuTransTranslation::TextTranslateBatch(
            config, {msime::i18n::tr(msime::i18n::StringId::backend_cred_s_0b5d7ed5)}, "zh", "en");
    }
    else
    {
        const CustomTranslation::Config config{Value(request, "endpoint"), Value(request, "apiKey")};
        if (!CustomTranslation::IsSupportedEndpoint(config.endpoint))
            return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_c443d669)};
        translated = CustomTranslation::TextTranslateBatch(
            config, {msime::i18n::tr(msime::i18n::StringId::backend_cred_s_0b5d7ed5)}, "ZH", "EN");
    }
    if (!translated.empty() && !translated.front().empty())
        return {true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_45e0faf6)};
    return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_d76f8c33)};
}
} // namespace

Result Run(const Request &request)
{
    // 翻译和联想的探测体都只构建一个匿名命名空间里的函数，Run 只做分发。
    if (request.service == "translation.ai")
        return TestTranslationOnce(request);
    if (request.service.rfind("translation.", 0) == 0)
        return TestTranslation(request);
    if (request.service == "voice.polish")
        return TestPolish(request);
    if (request.service == "ai.assistant")
        return TestChat(request);
    if (request.service == "voice.asr")
    {
        if (Value(request, "provider") != "doubao")
            return TestBatchAsr(request);
        const bool legacy = Value(request, "authMode") == "legacy";
        const std::string app_id = Value(request, "appId");
        const std::string token = Value(request, "token");
        if (!CloudTranslation::IsUsableSecret(token) || (legacy && !CloudTranslation::IsUsableSecret(app_id)))
            return {false, legacy ? msime::i18n::tr(msime::i18n::StringId::backend_cred_s_6814f48b)
                                  : msime::i18n::tr(msime::i18n::StringId::backend_cred_s_63e1ba37)};
        const std::string error = DoubaoAsrClient::TestCredentials(Value(request, "endpoint"), legacy, app_id, token,
                                                                   Value(request, "resourceId"));
        return error.empty()
                   ? Result{true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_258d2d1d)}
                   : Result{false,
                            std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_9b3fa75c)) + error};
    }
    return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_5114e280)};
}

ModelListResult FetchModels(const Request &request)
{
    if (request.service == "ai.assistant" && Value(request, "provider") == "jev")
        return {true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_a31630ef), {Jev::kModel}};
    // 语音转写和润色页的「查询模型」走同一条路：模型清单端点只依赖 Token 和接口地址，
    // 与服务类型无关。
    if (request.service != "ai.assistant" && request.service != "voice.asr" && request.service != "voice.polish")
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_bc47d537), {}};
    const std::string provider = Value(request, "provider");
    const std::string token = AiAssistant::RequestToken(provider, Value(request, "token"));
    const std::string endpoint = Value(request, "endpoint");
    if (AiAssistant::ProviderUsesToken(provider) && !CloudTranslation::IsUsableSecret(token))
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_63e1ba37), {}};
    if (!IsHttpEndpoint(endpoint))
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_03cd0faf), {}};

    const HttpResponse response = PerformJsonRequest(ModelListEndpoint(endpoint), token, nullptr, kMaxModelListBytes);
    if (response.code != CURLE_OK || response.status < 200 || response.status >= 300)
    {
        return {false,
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_cred_s_efed607b)) + ErrorDetail(response),
                {}};
    }

    try
    {
        const auto root = nlohmann::json::parse(response.body);
        std::vector<std::string> model_ids;
        if (root.contains("data") && root.at("data").is_array())
        {
            for (const auto &item : root.at("data"))
            {
                if (item.is_object() && item.contains("id") && item.at("id").is_string())
                {
                    model_ids.push_back(item.at("id").get<std::string>());
                }
            }
        }
        else if (root.is_array())
        {
            for (const auto &item : root)
            {
                if (item.is_object() && item.contains("id") && item.at("id").is_string())
                {
                    model_ids.push_back(item.at("id").get<std::string>());
                }
                else if (item.is_string())
                {
                    model_ids.push_back(item.get<std::string>());
                }
            }
        }

        if (model_ids.empty())
        {
            return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_71a648fc), {}};
        }

        std::sort(model_ids.begin(), model_ids.end());
        model_ids.erase(std::unique(model_ids.begin(), model_ids.end()), model_ids.end());
        return {true, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_159d84f3), std::move(model_ids)};
    }
    catch (...)
    {
        return {false, msime::i18n::tr(msime::i18n::StringId::backend_cred_s_451d9772), {}};
    }
}
} // namespace ApiCredentialTest
