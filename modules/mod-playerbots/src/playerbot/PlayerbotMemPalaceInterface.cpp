#include "PlayerbotMemPalaceInterface.h"

#include "Log.h"
#include "PlayerbotAIConfig.h"

#include "rapidjson/document.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <iomanip>
#include <locale>
#include <sstream>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace
{
    std::atomic<uint64_t> g_mcpRequestId{1000};

#ifndef _WIN32
    using Clock = std::chrono::steady_clock;

    bool WaitForSocket(int sock, bool writable, const Clock::time_point& deadline)
    {
        while (true)
        {
            auto now = Clock::now();
            if (now >= deadline)
                return false;

            auto remaining =
                std::chrono::duration_cast<std::chrono::microseconds>(deadline - now);

            timeval tv;
            tv.tv_sec = static_cast<long>(remaining.count() / 1000000);
            tv.tv_usec = static_cast<long>(remaining.count() % 1000000);

            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(sock, &fds);

            int rc = writable
                ? select(sock + 1, nullptr, &fds, nullptr, &tv)
                : select(sock + 1, &fds, nullptr, nullptr, &tv);

            if (rc > 0)
                return true;

            if (rc == 0)
                return false;

            if (errno != EINTR)
                return false;
        }
    }

    bool ConnectWithTimeout(const PlayerbotMemPalaceInterface::Endpoint& endpoint,
                            uint32_t timeoutSeconds,
                            int& outSock)
    {
        outSock = -1;

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;

        addrinfo* result = nullptr;
        std::string port = std::to_string(endpoint.port);

        int gai = getaddrinfo(endpoint.hostname.c_str(), port.c_str(), &hints, &result);
        if (gai != 0)
        {
            sLog.outError("BotMemPalace: getaddrinfo failed for %s: %s",
                          endpoint.hostname.c_str(), gai_strerror(gai));
            return false;
        }

        auto deadline = Clock::now() +
            std::chrono::seconds(std::max<uint32_t>(1, timeoutSeconds));

        for (addrinfo* ai = result; ai; ai = ai->ai_next)
        {
            int sock = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (sock < 0)
                continue;

            int flags = fcntl(sock, F_GETFL, 0);
            if (flags < 0 || fcntl(sock, F_SETFL, flags | O_NONBLOCK) < 0)
            {
                close(sock);
                continue;
            }

            int rc = connect(sock, ai->ai_addr, ai->ai_addrlen);
            if (rc == 0)
            {
                outSock = sock;
                freeaddrinfo(result);
                return true;
            }

            if (errno == EINPROGRESS && WaitForSocket(sock, true, deadline))
            {
                int socketError = 0;
                socklen_t len = sizeof(socketError);

                if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &socketError, &len) == 0 &&
                    socketError == 0)
                {
                    outSock = sock;
                    freeaddrinfo(result);
                    return true;
                }
            }

            close(sock);

            if (Clock::now() >= deadline)
                break;
        }

        freeaddrinfo(result);
        return false;
    }

    bool SendAll(int sock, const std::string& data,
                 const Clock::time_point& deadline)
    {
        size_t sent = 0;

        while (sent < data.size())
        {
            if (!WaitForSocket(sock, true, deadline))
                return false;

#ifdef MSG_NOSIGNAL
            int flags = MSG_NOSIGNAL;
#else
            int flags = 0;
#endif

            ssize_t rc = send(sock, data.data() + sent, data.size() - sent, flags);

            if (rc > 0)
            {
                sent += static_cast<size_t>(rc);
                continue;
            }

            if (rc < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                continue;

            return false;
        }

        return true;
    }

    bool ReceiveAll(int sock, std::string& response,
                    const Clock::time_point& deadline)
    {
        static constexpr size_t MAX_RESPONSE_BYTES = 2 * 1024 * 1024;

        char buffer[4096];

        while (response.size() < MAX_RESPONSE_BYTES)
        {
            if (!WaitForSocket(sock, false, deadline))
                return false;

            ssize_t rc = recv(sock, buffer, sizeof(buffer), 0);

            if (rc > 0)
            {
                response.append(buffer, static_cast<size_t>(rc));
                continue;
            }

            if (rc == 0)
                return true;

            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                continue;

            return false;
        }

        sLog.outError("BotMemPalace: HTTP response exceeded %u bytes",
                      static_cast<unsigned>(MAX_RESPONSE_BYTES));
        return false;
    }
#endif
}

PlayerbotMemPalaceInterface& PlayerbotMemPalaceInterface::Instance()
{
    static PlayerbotMemPalaceInterface instance;
    return instance;
}

PlayerbotMemPalaceInterface::PlayerbotMemPalaceInterface()
    : storeWorker(&PlayerbotMemPalaceInterface::WorkerLoop, this)
{
}

PlayerbotMemPalaceInterface::~PlayerbotMemPalaceInterface()
{
    {
        std::lock_guard<std::mutex> lock(queueMutex);
        stopping = true;

        // Do not delay shutdown by flushing stale episodic-memory writes.
        storeQueue.clear();
    }

    queueCv.notify_all();

    if (storeWorker.joinable())
        storeWorker.join();
}

std::string PlayerbotMemPalaceInterface::BuildSourceFile(
    uint64_t botGuid, uint64_t subjectGuid)
{
    return "/wow-turtle/playerbots/bot_" + std::to_string(botGuid) +
           "/subject_" + std::to_string(subjectGuid);
}

std::string PlayerbotMemPalaceInterface::BuildScopePrefix(
    uint64_t botGuid, uint64_t subjectGuid)
{
    return "[S:" + std::to_string(botGuid) +
           ":" + std::to_string(subjectGuid) + "]";
}

std::string PlayerbotMemPalaceInterface::EscapeJson(const std::string& input)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());

    for (unsigned char c : input)
    {
        switch (c)
        {
        case '"':  out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\b': out << "\\b";  break;
        case '\f': out << "\\f";  break;
        case '\n': out << "\\n";  break;
        case '\r': out << "\\r";  break;
        case '\t': out << "\\t";  break;

        default:
            if (c < 0x20)
            {
                out << "\\u"
                    << std::hex << std::setw(4) << std::setfill('0')
                    << static_cast<unsigned>(c)
                    << std::dec << std::setw(0);
            }
            else
            {
                out << static_cast<char>(c);
            }
        }
    }

    return out.str();
}

std::string PlayerbotMemPalaceInterface::BuildToolCall(
    const std::string& toolName, const std::string& argumentsJson)
{
    uint64_t id = g_mcpRequestId.fetch_add(1);

    std::ostringstream body;
    body.imbue(std::locale::classic());

    body << "{"
         << "\"jsonrpc\":\"2.0\","
         << "\"id\":" << id << ","
         << "\"method\":\"tools/call\","
         << "\"params\":{"
         << "\"name\":\"" << EscapeJson(toolName) << "\","
         << "\"arguments\":" << argumentsJson
         << "}"
         << "}";

    return body.str();
}

std::vector<std::string> PlayerbotMemPalaceInterface::Search(
    uint64_t botGuid, uint64_t subjectGuid, const std::string& query)
{
    std::vector<std::string> memories;
    const std::string expectedSource = BuildSourceFile(botGuid, subjectGuid);

    const std::string raw = SearchRaw(botGuid, subjectGuid, query);
    if (raw.empty())
        return memories;

    rapidjson::Document outer;
    outer.Parse(raw.c_str());

    if (outer.HasParseError() || !outer.IsObject() ||
        !outer.HasMember("result") || !outer["result"].IsObject())
    {
        sLog.outError("BotMemPalace: malformed MCP search response");
        return memories;
    }

    const rapidjson::Value& result = outer["result"];

    if (!result.HasMember("content") || !result["content"].IsArray())
        return memories;

    // MCP wraps the MemPalace tool result as text containing another JSON
    // document. Parse every text content item defensively, although stock
    // MemPalace currently returns one.
    for (auto const& item : result["content"].GetArray())
    {
        if (!item.IsObject() ||
            !item.HasMember("text") ||
            !item["text"].IsString())
        {
            continue;
        }

        rapidjson::Document inner;
        inner.Parse(item["text"].GetString());

        if (inner.HasParseError() || !inner.IsObject() ||
            !inner.HasMember("results") || !inner["results"].IsArray())
        {
            continue;
        }

        for (auto const& memoryResult : inner["results"].GetArray())
        {
            if (!memoryResult.IsObject() ||
                !memoryResult.HasMember("text") ||
                !memoryResult["text"].IsString() ||
                !memoryResult.HasMember("source_path") ||
                !memoryResult["source_path"].IsString())
            {
                continue;
            }

            // Fail closed even though the MCP search itself already uses an
            // exact source_file filter. A result may only reach the LLM when
            // MemPalace echoes the exact bot+subject source identity we asked
            // for. This protects against backend/protocol regressions.
            if (expectedSource != memoryResult["source_path"].GetString())
            {
                sLog.outError(
                    "BotMemPalace: rejected search result with mismatched source_path");
                continue;
            }

            std::string memory = memoryResult["text"].GetString();

            // Runtime writes contain a scope line solely to make MemPalace's
            // content-derived drawer id bot+subject-specific:
            //
            //   [S:<botGuid>:<subjectGuid>]
            //
            // source_file already enforces retrieval isolation. The scope
            // marker is internal metadata and must never reach the LLM.
            if (memory.rfind("[S:", 0) == 0)
            {
                size_t newline = memory.find('\n');
                if (newline == std::string::npos)
                    memory.clear();
                else
                    memory.erase(0, newline + 1);
            }

            if (!memory.empty())
                memories.push_back(std::move(memory));
        }
    }

    return memories;
}

std::string PlayerbotMemPalaceInterface::SearchRaw(
    uint64_t botGuid, uint64_t subjectGuid, const std::string& query)
{
    if (!sPlayerbotAIConfig.memPalaceEnabled)
        return {};

    Endpoint endpoint;
    endpoint.hostname = sPlayerbotAIConfig.memPalaceEndPointUrl.hostname;
    endpoint.path = sPlayerbotAIConfig.memPalaceEndPointUrl.path;
    endpoint.port = sPlayerbotAIConfig.memPalaceEndPointUrl.port;
    endpoint.https = sPlayerbotAIConfig.memPalaceEndPointUrl.https;

    const std::string token = sPlayerbotAIConfig.memPalaceToken;
    const uint32_t timeout = std::max<uint32_t>(1, sPlayerbotAIConfig.memPalaceTimeout);
    const uint32_t limit =
        std::max<uint32_t>(1, std::min<uint32_t>(100, sPlayerbotAIConfig.memPalaceMaxResults));
    const float maxDistance =
        std::max(0.0f, std::min(2.0f, sPlayerbotAIConfig.memPalaceMaxDistance));

    std::ostringstream args;
    args.imbue(std::locale::classic());
    args << std::fixed << std::setprecision(3);

    args << "{"
         << "\"query\":\"" << EscapeJson(query) << "\","
         << "\"wing\":\"playerbots\","
         << "\"room\":\"conversations\","
         << "\"source_file\":\""
         << EscapeJson(BuildSourceFile(botGuid, subjectGuid)) << "\","
         << "\"limit\":" << limit << ","
         << "\"max_distance\":" << maxDistance
         << "}";

    std::string response;
    if (!PostJson(endpoint, token,
                  BuildToolCall("mempalace_search", args.str()),
                  timeout, response))
    {
        return {};
    }

    return response;
}

void PlayerbotMemPalaceInterface::QueueStore(
    uint64_t botGuid, uint64_t subjectGuid, const std::string& content)
{
    if (!sPlayerbotAIConfig.memPalaceEnabled || content.empty())
        return;

    Endpoint endpoint;
    endpoint.hostname = sPlayerbotAIConfig.memPalaceEndPointUrl.hostname;
    endpoint.path = sPlayerbotAIConfig.memPalaceEndPointUrl.path;
    endpoint.port = sPlayerbotAIConfig.memPalaceEndPointUrl.port;
    endpoint.https = sPlayerbotAIConfig.memPalaceEndPointUrl.https;

    const std::string sourceFile = BuildSourceFile(botGuid, subjectGuid);
    const std::string scopedContent =
        BuildScopePrefix(botGuid, subjectGuid) + "\n" + content;

    std::ostringstream args;
    args.imbue(std::locale::classic());

    args << "{"
         << "\"wing\":\"playerbots\","
         << "\"room\":\"conversations\","
         << "\"content\":\"" << EscapeJson(scopedContent) << "\","
         << "\"source_file\":\"" << EscapeJson(sourceFile) << "\","
         << "\"added_by\":\"wow-turtle-playerbots\""
         << "}";

    StoreRequest request;
    request.endpoint = std::move(endpoint);
    request.token = sPlayerbotAIConfig.memPalaceToken;
    request.timeoutSeconds =
        std::max<uint32_t>(1, sPlayerbotAIConfig.memPalaceTimeout);
    request.body = BuildToolCall("mempalace_add_drawer", args.str());

    {
        std::lock_guard<std::mutex> lock(queueMutex);

        if (stopping)
            return;

        if (storeQueue.size() >= MAX_PENDING_STORES)
        {
            sLog.outError(
                "BotMemPalace: write queue full (%u); dropping episodic memory",
                static_cast<unsigned>(MAX_PENDING_STORES));
            return;
        }

        storeQueue.push_back(std::move(request));
    }

    queueCv.notify_one();
}

void PlayerbotMemPalaceInterface::WorkerLoop()
{
    while (true)
    {
        StoreRequest request;

        {
            std::unique_lock<std::mutex> lock(queueMutex);

            queueCv.wait(lock, [this]
            {
                return stopping || !storeQueue.empty();
            });

            if (stopping)
                return;

            request = std::move(storeQueue.front());
            storeQueue.pop_front();
        }

        std::string response;
        if (!PostJson(request.endpoint, request.token, request.body,
                      request.timeoutSeconds, response))
        {
            sLog.outError(
                "BotMemPalace: queued memory write failed; continuing without persistence");
        }
    }
}

bool PlayerbotMemPalaceInterface::PostJson(
    const Endpoint& endpoint,
    const std::string& token,
    const std::string& body,
    uint32_t timeoutSeconds,
    std::string& responseBody)
{
    responseBody.clear();

    if (endpoint.https)
    {
        // Current MemPalace deployment is loopback HTTP. Do not silently
        // pretend HTTPS is supported by this transport.
        sLog.outError(
            "BotMemPalace: HTTPS endpoint configured but HTTPS transport is not implemented");
        return false;
    }

#ifdef _WIN32
    sLog.outError(
        "BotMemPalace: HTTP transport is not implemented on Windows");
    return false;
#else
    int sock = -1;

    if (!ConnectWithTimeout(endpoint, timeoutSeconds, sock))
    {
        sLog.outError("BotMemPalace: connection to %s:%d failed",
                      endpoint.hostname.c_str(), endpoint.port);
        return false;
    }

    const auto deadline = Clock::now() +
        std::chrono::seconds(std::max<uint32_t>(1, timeoutSeconds));

    std::ostringstream request;
    request.imbue(std::locale::classic());

    request << "POST " << endpoint.path << " HTTP/1.1\r\n"
            << "Host: " << endpoint.hostname << "\r\n"
            << "Content-Type: application/json\r\n"
            << "Accept: application/json\r\n"
            << "Connection: close\r\n";

    if (!token.empty())
        request << "Authorization: Bearer " << token << "\r\n";

    request << "Content-Length: " << body.size() << "\r\n"
            << "\r\n"
            << body;

    const std::string requestText = request.str();

    if (!SendAll(sock, requestText, deadline))
    {
        sLog.outError("BotMemPalace: HTTP send failed");
        close(sock);
        return false;
    }

    std::string rawResponse;
    bool received = ReceiveAll(sock, rawResponse, deadline);
    close(sock);

    if (!received)
    {
        sLog.outError("BotMemPalace: HTTP receive timed out or failed");
        return false;
    }

    size_t firstLineEnd = rawResponse.find("\r\n");
    if (firstLineEnd == std::string::npos)
    {
        sLog.outError("BotMemPalace: malformed HTTP response");
        return false;
    }

    std::istringstream statusLine(rawResponse.substr(0, firstLineEnd));
    std::string httpVersion;
    int statusCode = 0;
    statusLine >> httpVersion >> statusCode;

    if (statusCode != 200)
    {
        sLog.outError("BotMemPalace: HTTP status %d", statusCode);
        return false;
    }

    size_t bodyStart = rawResponse.find("\r\n\r\n");
    if (bodyStart == std::string::npos)
    {
        sLog.outError("BotMemPalace: HTTP response has no body separator");
        return false;
    }

    responseBody = rawResponse.substr(bodyStart + 4);
    return true;
#endif
}
