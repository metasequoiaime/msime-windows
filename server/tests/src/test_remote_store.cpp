#include "settings/remote_store.h"
#include "settings/remote_store_internal.h"
#include "tests/includes/test_framework.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

// 传输层的离线验证：SigV4 签名、URI 编码、URL 拆分与响应头解析。
// 真实服务器的端到端验证不在这里，它需要网络，放在手工回归里。

// AWS 官方文档里的两个 SigV4 测试向量。签名逻辑错一位，真实 S3 会直接 403，
// 而本地没有 S3 可连，所以这两个向量是唯一能离线验证正确性的手段。
TEST_CASE(sigv4_matches_aws_documented_get_object_vector)
{
    user_data_sync::S3Options options;
    options.region = "us-east-1";
    options.access_key = "AKIAIOSFODNN7EXAMPLE";
    options.secret_key = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
    options.path_style = false;
    options.bucket = "examplebucket";

    const std::vector<std::pair<std::string, std::string>> headers = {
        {"host", "examplebucket.s3.amazonaws.com"},
        {"range", "bytes=0-9"},
        {"x-amz-content-sha256", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"x-amz-date", "20130524T000000Z"},
    };
    const user_data_sync::S3Signature signature =
        user_data_sync::S3Sign(options, "GET", "/test.txt", "", headers,
                               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", 1369353600);
    REQUIRE_EQ(signature.signature, std::string("f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41"));
    REQUIRE_EQ(signature.amz_date, std::string("20130524T000000Z"));
}

TEST_CASE(sigv4_matches_aws_documented_put_object_vector)
{
    user_data_sync::S3Options options;
    options.region = "us-east-1";
    options.access_key = "AKIAIOSFODNN7EXAMPLE";
    options.secret_key = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
    options.path_style = false;
    options.bucket = "examplebucket";

    const std::string payload = "44ce7dd67c959e0d3524ffac1771dfbba87d2b6b4b4e99e42034a8b803f8b072";
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"date", "Fri, 24 May 2013 00:00:00 GMT"},
        {"host", "examplebucket.s3.amazonaws.com"},
        {"x-amz-content-sha256", payload},
        {"x-amz-date", "20130524T000000Z"},
    };
    const user_data_sync::S3Signature signature =
        user_data_sync::S3Sign(options, "PUT", "/test%24file.text", "", headers, payload, 1369353600);
    REQUIRE_EQ(signature.signature, std::string("1f0f03a2f9e50fde0c0a81574e56504b7c8a90148de788439fd654821bcab381"));
}

TEST_CASE(empty_payload_hash_is_sha256_of_nothing)
{
    REQUIRE_EQ(user_data_sync::EmptyPayloadSha256(),
               std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
}

TEST_CASE(uri_encode_matches_sigv4_rules)
{
    // SigV4 要求空格编成 %20 而不是 +，斜杠在对象 key 里保留。
    REQUIRE_EQ(user_data_sync::detail::UriEncode("a b", true), std::string("a%20b"));
    REQUIRE_EQ(user_data_sync::detail::UriEncode("a/b", false), std::string("a/b"));
    REQUIRE_EQ(user_data_sync::detail::UriEncode("a/b", true), std::string("a%2Fb"));
    REQUIRE_EQ(user_data_sync::detail::UriEncode("A-z_0.9~", true), std::string("A-z_0.9~"));
    REQUIRE_EQ(user_data_sync::detail::UriEncode("水", true), std::string("%E6%B0%B4"));
}

TEST_CASE(canonical_query_sorts_by_encoded_name)
{
    const std::vector<std::pair<std::string, std::string>> params = {{"prefix", "a b"}, {"list-type", "2"}};
    REQUIRE_EQ(user_data_sync::detail::CanonicalQuery(params), std::string("list-type=2&prefix=a%20b"));
}

TEST_CASE(split_url_handles_ports_and_ipv6)
{
    std::string scheme;
    std::string host;
    std::string port;
    std::string path;
    REQUIRE(user_data_sync::detail::SplitUrl("https://s3.example.com/bucket/key", scheme, host, port, path));
    REQUIRE_EQ(scheme, std::string("https"));
    REQUIRE_EQ(host, std::string("s3.example.com"));
    REQUIRE_EQ(port, std::string("443"));
    REQUIRE_EQ(path, std::string("/bucket/key"));

    REQUIRE(user_data_sync::detail::SplitUrl("http://127.0.0.1:9000/b", scheme, host, port, path));
    REQUIRE_EQ(host, std::string("127.0.0.1"));
    REQUIRE_EQ(port, std::string("9000"));

    // IPv6 字面量里的冒号不能被当成端口分隔。
    REQUIRE(user_data_sync::detail::SplitUrl("https://[::1]:8443/b", scheme, host, port, path));
    REQUIRE_EQ(host, std::string("[::1]"));
    REQUIRE_EQ(port, std::string("8443"));

    REQUIRE(user_data_sync::detail::SplitUrl("https://[::1]/b", scheme, host, port, path));
    REQUIRE_EQ(host, std::string("[::1]"));
    REQUIRE_EQ(port, std::string("443"));

    // 域名里的端口必须从 host 里剥掉，否则 S3 的 canonical host 会错、签名对不上。
    REQUIRE(user_data_sync::detail::SplitUrl("https://minio.local:9000", scheme, host, port, path));
    REQUIRE_EQ(host, std::string("minio.local"));
    REQUIRE_EQ(port, std::string("9000"));
    REQUIRE_EQ(path, std::string("/"));
}

TEST_CASE(split_url_rejects_non_http_schemes)
{
    std::string scheme;
    std::string host;
    std::string port;
    std::string path;
    REQUIRE(!user_data_sync::detail::SplitUrl("file:///C:/x", scheme, host, port, path));
    REQUIRE(!user_data_sync::detail::IsSupportedUrl("file:///C:/x"));
    REQUIRE(user_data_sync::detail::IsSupportedUrl("https://a"));
}

TEST_CASE(join_url_does_not_double_slash)
{
    REQUIRE_EQ(user_data_sync::detail::JoinUrl("https://dav.example.com/msime/", "devices/a.json"),
               std::string("https://dav.example.com/msime/devices/a.json"));
    REQUIRE_EQ(user_data_sync::detail::JoinUrl("https://dav.example.com/msime", "devices/a.json"),
               std::string("https://dav.example.com/msime/devices/a.json"));
}

TEST_CASE(url_root_keeps_only_scheme_and_authority)
{
    REQUIRE_EQ(user_data_sync::detail::UrlRoot("https://dav.example.com/dav/msime"),
               std::string("https://dav.example.com"));
    REQUIRE_EQ(user_data_sync::detail::UrlRoot("http://127.0.0.1:9000/a/b"), std::string("http://127.0.0.1:9000"));
    REQUIRE_EQ(user_data_sync::detail::UrlRoot("https://dav.example.com"), std::string("https://dav.example.com"));
}

// base 地址里的中文必须只编码一次：先解码再统一编码。填原文和填编码过的都要落到
// 同一个结果，后面再 JoinUrl 拼 msime 也不能冒出 %25。
TEST_CASE(webdav_canonical_base_url_encodes_path_exactly_once)
{
    using user_data_sync::detail::CanonicalBaseUrl;
    REQUIRE_EQ(CanonicalBaseUrl("https://dav.jianguoyun.com/dav"), std::string("https://dav.jianguoyun.com/dav"));
    // 末尾斜杠去掉。
    REQUIRE_EQ(CanonicalBaseUrl("https://dav.jianguoyun.com/dav/"), std::string("https://dav.jianguoyun.com/dav"));
    // 中文目录：原文进、%XX 出。
    REQUIRE_EQ(CanonicalBaseUrl("https://dav.jianguoyun.com/dav/我的坚果云"),
               std::string("https://dav.jianguoyun.com/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91"));
    // 已经编码过的输入不二次编码。
    REQUIRE_EQ(CanonicalBaseUrl("https://dav.jianguoyun.com/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91"),
               std::string("https://dav.jianguoyun.com/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91"));
    // 只有 host。
    REQUIRE_EQ(CanonicalBaseUrl("https://dav.jianguoyun.com/"), std::string("https://dav.jianguoyun.com"));
}

TEST_CASE(webdav_sync_subdirectory_never_double_encodes)
{
    using user_data_sync::detail::CanonicalBaseUrl;
    using user_data_sync::detail::JoinUrl;
    const std::string base = CanonicalBaseUrl("https://dav.jianguoyun.com/dav/我的坚果云");
    const std::string with_subdirectory = JoinUrl(base, "msime");
    REQUIRE(with_subdirectory.find("%25") == std::string::npos);
    REQUIRE_EQ(with_subdirectory,
               std::string("https://dav.jianguoyun.com/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91/msime"));
}

// 上级目录只砍一层路径。scheme 里的 "//" 不是路径分隔；只有 host 时没有上级。
TEST_CASE(webdav_parent_url_stops_at_authority)
{
    using user_data_sync::detail::ParentOf;
    REQUIRE_EQ(ParentOf("https://dav.jianguoyun.com/dav/msime"), std::string("https://dav.jianguoyun.com/dav"));
    REQUIRE_EQ(ParentOf("https://dav.jianguoyun.com/dav/msime/"), std::string("https://dav.jianguoyun.com/dav"));
    REQUIRE_EQ(ParentOf("https://dav.jianguoyun.com/dav"), std::string("https://dav.jianguoyun.com"));
    REQUIRE_EQ(ParentOf("https://dav.jianguoyun.com"), std::string());
    REQUIRE_EQ(ParentOf("https://dav.jianguoyun.com/"), std::string());
    // 端口不能吃掉一段路径。
    REQUIRE_EQ(ParentOf("https://host:8443/a/b"), std::string("https://host:8443/a"));
    REQUIRE_EQ(ParentOf("https://host:8443/a"), std::string("https://host:8443"));
    // 方括号 IPv6 里的冒号不是端口分隔。
    REQUIRE_EQ(ParentOf("https://[::1]:8443/a/b"), std::string("https://[::1]:8443/a"));
    REQUIRE_EQ(ParentOf("https://[::1]/a"), std::string("https://[::1]"));
}

// 带认证的请求会先收到 401 挑战再收到 200。挑战块里的 Content-Length: 0 不是最终响应
// 的事实，取头必须只看最后一个响应块——真实坚果云上 HEAD 就踩过这个坑。
TEST_CASE(header_value_ignores_the_auth_challenge_block)
{
    const std::string headers = "HTTP/1.1 401 Unauthorized\r\n"
                                "Content-Length: 0\r\n"
                                "WWW-Authenticate: Basic realm=\"nutstore\"\r\n"
                                "\r\n"
                                "HTTP/1.1 200 OK\r\n"
                                "Content-Length: 4321\r\n"
                                "Last-Modified: Mon, 09 Nov 2026 14:58:58 GMT\r\n"
                                "\r\n";
    REQUIRE_EQ(user_data_sync::detail::HeaderValue(headers, "content-length"), std::string("4321"));
    REQUIRE_EQ(user_data_sync::detail::HeaderValue(headers, "last-modified"),
               std::string("Mon, 09 Nov 2026 14:58:58 GMT"));
    // 只有挑战块时仍然能取到（用于 401 的错误描述）。
    const std::string only_challenge = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n";
    REQUIRE_EQ(user_data_sync::detail::HeaderValue(only_challenge, "content-length"), std::string("0"));
}

// 坚果云的默认目录叫「我的坚果云」。服务端回的 href 是百分号编码（大小写不定），用户填的
// base 可能是原文也可能是编码过的；两边不先解码再比，List 就永远是空的。
TEST_CASE(webdav_href_to_key_decodes_both_sides)
{
    using user_data_sync::detail::WebDavHrefToKey;
    const std::string encoded_href = "/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91/msime/devices/abc.json";
    const std::string lower_href = "/dav/%e6%88%91%e7%9a%84%e5%9d%9a%e6%9e%9c%e4%ba%91/msime/devices/abc.json";
    const std::string raw_base = "https://dav.jianguoyun.com/dav/我的坚果云/msime";
    const std::string encoded_base =
        "https://dav.jianguoyun.com/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91/msime/";
    REQUIRE_EQ(WebDavHrefToKey(encoded_href, raw_base), std::string("devices/abc.json"));
    REQUIRE_EQ(WebDavHrefToKey(lower_href, encoded_base), std::string("devices/abc.json"));
    // 完整 URL 形式的 href、目录项的尾斜杠。
    REQUIRE_EQ(WebDavHrefToKey("https://dav.jianguoyun.com" + encoded_href, raw_base), std::string("devices/abc.json"));
    REQUIRE_EQ(WebDavHrefToKey("/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91/msime/devices/", raw_base),
               std::string("devices"));
    // base 自己。
    REQUIRE_EQ(WebDavHrefToKey("/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91/msime/", raw_base), std::string());
    // 只共享前缀字符、不在 base 之下的（msime-old）不能被当成 base 里的东西。
    REQUIRE(WebDavHrefToKey("/dav/x/msime-old/a.zip", "https://h/dav/x/msime").find('/') != std::string::npos);
}

// 集合地址先发带尾斜杠的规范写法（nginx 的 dav 模块只认这种 MKCOL），回 404 / 409 再试无斜杠写法。
TEST_CASE(webdav_collection_request_falls_back_without_trailing_slash)
{
    using user_data_sync::detail::CollectionUrl;
    using user_data_sync::detail::HttpRequest;
    using user_data_sync::detail::HttpResponse;
    using user_data_sync::detail::PerformOnCollection;

    REQUIRE_EQ(CollectionUrl("https://h/dav/msime"), std::string("https://h/dav/msime/"));
    REQUIRE_EQ(CollectionUrl("https://h/dav/msime/"), std::string("https://h/dav/msime/"));

    std::vector<std::string> urls;
    const auto fake = [&](std::map<std::string, long> statuses) {
        return [&urls, statuses](const HttpRequest &request) {
            urls.push_back(request.url);
            HttpResponse response;
            const auto found = statuses.find(request.url);
            response.status = found == statuses.end() ? 500 : found->second;
            response.body = request.url;
            return response;
        };
    };
    HttpRequest mkcol;
    mkcol.method = "MKCOL";
    mkcol.url = "https://h/dav/msime";

    // nginx：带斜杠一次成功，不再多发。
    urls.clear();
    REQUIRE_EQ(PerformOnCollection(mkcol, fake({{"https://h/dav/msime/", 201}})).status, 201L);
    REQUIRE_EQ(urls.size(), std::size_t(1));

    // 只认无斜杠写法的服务端：回退后成功；405「已存在」也算。
    urls.clear();
    REQUIRE_EQ(PerformOnCollection(mkcol, fake({{"https://h/dav/msime/", 409}, {"https://h/dav/msime", 201}})).status,
               201L);
    REQUIRE_EQ(urls.size(), std::size_t(2));
    REQUIRE_EQ(urls[1], std::string("https://h/dav/msime"));
    REQUIRE_EQ(PerformOnCollection(mkcol, fake({{"https://h/dav/msime/", 409}, {"https://h/dav/msime", 405}})).status,
               405L);

    // 两种都失败时保留规范写法的响应，报错以它为准。
    const HttpResponse both =
        PerformOnCollection(mkcol, fake({{"https://h/dav/msime/", 409}, {"https://h/dav/msime", 403}}));
    REQUIRE_EQ(both.status, 409L);
    REQUIRE_EQ(both.body, std::string("https://h/dav/msime/"));

    // PROPFIND 的 405 不是成功；401 之类不回退。
    HttpRequest propfind;
    propfind.method = "PROPFIND";
    propfind.url = "https://h/dav/msime";
    REQUIRE_EQ(
        PerformOnCollection(propfind, fake({{"https://h/dav/msime/", 404}, {"https://h/dav/msime", 405}})).status,
        404L);
    REQUIRE_EQ(
        PerformOnCollection(propfind, fake({{"https://h/dav/msime/", 404}, {"https://h/dav/msime", 207}})).status,
        207L);
    urls.clear();
    REQUIRE_EQ(PerformOnCollection(propfind, fake({{"https://h/dav/msime/", 401}})).status, 401L);
    REQUIRE_EQ(urls.size(), std::size_t(1));

    // 调用方本来就带斜杠的地址没有另一种写法可试。
    propfind.url = "https://h/dav/msime/";
    urls.clear();
    REQUIRE_EQ(PerformOnCollection(propfind, fake({{"https://h/dav/msime/", 404}})).status, 404L);
    REQUIRE_EQ(urls.size(), std::size_t(1));
}

TEST_CASE(xml_entities_decode_in_one_pass)
{
    using user_data_sync::detail::XmlDecodeEntities;
    REQUIRE_EQ(XmlDecodeEntities("a&amp;b"), std::string("a&b"));
    // 逐个替换的写法会把 &amp;lt; 多解一层成 <。
    REQUIRE_EQ(XmlDecodeEntities("&amp;lt;"), std::string("&lt;"));
    REQUIRE_EQ(XmlDecodeEntities("&quot;etag&quot;"), std::string("\"etag\""));
    REQUIRE_EQ(XmlDecodeEntities("&#38;&#x41;&#x6C34;"), std::string("&A\xE6\xB0\xB4"));
    // 认不出的实体原样保留。
    REQUIRE_EQ(XmlDecodeEntities("&nbsp; & x"), std::string("&nbsp; & x"));
}

TEST_CASE(percent_decode_keeps_malformed_sequences)
{
    using user_data_sync::detail::PercentDecode;
    REQUIRE_EQ(PercentDecode("a%20b"), std::string("a b"));
    REQUIRE_EQ(PercentDecode("%E6%B0%B4"), std::string("\xE6\xB0\xB4"));
    REQUIRE_EQ(PercentDecode("100%"), std::string("100%"));
    REQUIRE_EQ(PercentDecode("%zz"), std::string("%zz"));
}
