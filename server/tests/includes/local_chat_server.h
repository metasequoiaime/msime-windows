#pragma once

#include <winsock2.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace test
{
inline std::string LowerAscii(std::string text)
{
    for (char &c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

struct HttpRequest
{
    std::string method;
    std::string path;
    std::vector<std::pair<std::string, std::string>> headers;

    bool HasHeader(const std::string &name) const
    {
        return FindHeader(name) != nullptr;
    }

    std::string HeaderValue(const std::string &name) const
    {
        const auto *found = FindHeader(name);
        return found ? found->second : std::string();
    }

  private:
    const std::pair<std::string, std::string> *FindHeader(const std::string &name) const
    {
        for (const auto &header : headers)
            if (LowerAscii(header.first) == LowerAscii(name))
                return &header;
        return nullptr;
    }
};

class LocalChatServer
{
  public:
    static constexpr const char *kCandidateContent = "{\\\"candidates\\\":[{\\\"text\\\":\\\"local-candidate\\\"}]}";

    LocalChatServer()
    {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
            throw std::runtime_error("WSAStartup failed");
        try
        {
            Listen();
        }
        catch (...)
        {
            WSACleanup();
            throw;
        }
        worker_ = std::thread([this] { Run(); });
    }

    ~LocalChatServer()
    {
        stop_ = true;
        if (worker_.joinable())
            worker_.join();
        closesocket(listener_);
        WSACleanup();
    }

    LocalChatServer(const LocalChatServer &) = delete;
    LocalChatServer &operator=(const LocalChatServer &) = delete;

    const std::string &Endpoint() const
    {
        return endpoint_;
    }

    bool WaitForRequests(std::size_t count, std::chrono::milliseconds timeout = std::chrono::seconds(30))
    {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return requests_.size() >= count; });
    }

    std::vector<HttpRequest> Requests() const
    {
        std::lock_guard lock(mutex_);
        return requests_;
    }

  private:
    void Listen()
    {
        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener_ == INVALID_SOCKET)
            throw std::runtime_error("socket failed");
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (bind(listener_, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 || listen(listener_, 4) != 0)
        {
            closesocket(listener_);
            throw std::runtime_error("bind or listen failed");
        }
        int length = sizeof(address);
        if (getsockname(listener_, reinterpret_cast<sockaddr *>(&address), &length) != 0)
        {
            closesocket(listener_);
            throw std::runtime_error("getsockname failed");
        }
        endpoint_ = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/v1/chat/completions";
    }

    void Run()
    {
        while (!stop_)
        {
            fd_set readers;
            FD_ZERO(&readers);
            FD_SET(listener_, &readers);
            timeval timeout{0, 50000};
            if (select(0, &readers, nullptr, nullptr, &timeout) <= 0)
                continue;
            SOCKET client = accept(listener_, nullptr, nullptr);
            if (client == INVALID_SOCKET)
                continue;
            Serve(client);
            closesocket(client);
        }
    }

    void Serve(SOCKET client)
    {
        DWORD receive_timeout = 30000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&receive_timeout),
                   sizeof(receive_timeout));
        std::string raw;
        const std::size_t header_end = ReadHeaders(client, raw);
        if (header_end == std::string::npos)
            return;
        HttpRequest request = Parse(raw.substr(0, header_end));
        const std::size_t body_start = header_end + 4;
        const std::size_t body_length = ContentLength(request);
        if (LowerAscii(request.HeaderValue("Expect")) == "100-continue")
            Send(client, "HTTP/1.1 100 Continue\r\n\r\n");
        if (!ReadBody(client, raw, body_start + body_length))
            return;
        {
            std::lock_guard lock(mutex_);
            requests_.push_back(request);
        }
        cv_.notify_all();
        Reply(client, request);
    }

    void Reply(SOCKET client, const HttpRequest &request)
    {
        std::string status = "200 OK";
        std::string body;
        if (EndsWith(request.path, "/chat/completions"))
            body = "{\"choices\":[{\"message\":{\"content\":\"" + std::string(kCandidateContent) + "\"}}]}";
        else if (EndsWith(request.path, "/models"))
            body = "{\"data\":[{\"id\":\"m1\"}]}";
        else
        {
            status = "404 Not Found";
            body = "{\"error\":{\"message\":\"not found\"}}";
        }
        Send(client, "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
                         std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
    }

    static void Send(SOCKET client, const std::string &data)
    {
        send(client, data.data(), static_cast<int>(data.size()), 0);
    }

    static std::size_t ReadHeaders(SOCKET client, std::string &raw)
    {
        char buffer[1024];
        for (;;)
        {
            const std::size_t found = raw.find("\r\n\r\n");
            if (found != std::string::npos)
                return found;
            const int received = recv(client, buffer, sizeof(buffer), 0);
            if (received <= 0)
                return std::string::npos;
            raw.append(buffer, static_cast<std::size_t>(received));
        }
    }

    static bool ReadBody(SOCKET client, std::string &raw, std::size_t total)
    {
        char buffer[4096];
        while (raw.size() < total)
        {
            const std::size_t wanted = std::min(sizeof(buffer), total - raw.size());
            const int received = recv(client, buffer, static_cast<int>(wanted), 0);
            if (received <= 0)
                return false;
            raw.append(buffer, static_cast<std::size_t>(received));
        }
        return true;
    }

    static HttpRequest Parse(const std::string &head)
    {
        HttpRequest request;
        const std::size_t line_end = head.find("\r\n");
        const std::string request_line = head.substr(0, line_end);
        const std::size_t first_space = request_line.find(' ');
        const std::size_t second_space =
            first_space == std::string::npos ? std::string::npos : request_line.find(' ', first_space + 1);
        if (second_space != std::string::npos)
        {
            request.method = request_line.substr(0, first_space);
            request.path = request_line.substr(first_space + 1, second_space - first_space - 1);
        }
        std::size_t position = line_end == std::string::npos ? head.size() : line_end + 2;
        while (position < head.size())
        {
            std::size_t end = head.find("\r\n", position);
            if (end == std::string::npos)
                end = head.size();
            const std::string line = head.substr(position, end - position);
            const std::size_t colon = line.find(':');
            if (colon != std::string::npos)
            {
                std::size_t value_start = colon + 1;
                while (value_start < line.size() && line[value_start] == ' ')
                    ++value_start;
                request.headers.emplace_back(line.substr(0, colon), line.substr(value_start));
            }
            position = end + 2;
        }
        return request;
    }

    static std::size_t ContentLength(const HttpRequest &request)
    {
        const std::string value = request.HeaderValue("Content-Length");
        return value.empty() ? 0 : static_cast<std::size_t>(std::stoul(value));
    }

    static bool EndsWith(const std::string &text, const std::string &suffix)
    {
        return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    SOCKET listener_ = INVALID_SOCKET;
    std::string endpoint_;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<HttpRequest> requests_;
};
} // namespace test
