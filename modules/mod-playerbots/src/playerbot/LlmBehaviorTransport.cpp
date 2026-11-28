#include "LlmBehaviorTransport.h"

#include "Log.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sstream>

#include <openssl/ssl.h>
#include <openssl/err.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace
{
    using LlmClock = std::chrono::steady_clock;

#ifdef _WIN32
    typedef SOCKET LlmSocket;
    const LlmSocket LLM_NO_SOCKET = INVALID_SOCKET;
#else
    typedef int LlmSocket;
    const LlmSocket LLM_NO_SOCKET = -1;
#endif

    // The answer is one small JSON object inside a small envelope.
    const size_t LLM_MAX_RESPONSE_BYTES = 256 * 1024;

    // ---- availability gate ---------------------------------------------
    // Global (not per bot): one endpoint serves every bot. All state is
    // atomic; nothing here blocks or takes a lock.
    //
    //   AVAILABLE   -> requests pass.
    //   UNAVAILABLE -> a request failed. Until g_retryAtMs nothing is sent
    //                  at all (Post() returns at once).
    //   PROBING     -> the backoff ran out and exactly one request was let
    //                  through. Its outcome decides: AVAILABLE again, or
    //                  UNAVAILABLE with a fresh backoff. Everyone else keeps
    //                  getting the immediate empty result meanwhile.
    enum LlmAvailability : int
    {
        LLM_AVAILABLE = 0,
        LLM_UNAVAILABLE = 1,
        LLM_PROBING = 2
    };

    std::atomic<int> g_availability{ LLM_AVAILABLE };
    std::atomic<int64_t> g_retryAtMs{ 0 };

    int64_t LlmNowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(LlmClock::now().time_since_epoch()).count();
    }

    // False when the request must not be sent: the backoff is active, or
    // another request already is the recovery probe.
    bool LlmBeginRequest()
    {
        int const state = g_availability.load(std::memory_order_acquire);

        if (state == LLM_AVAILABLE)
            return true;

        if (state == LLM_PROBING)
            return false;

        if (LlmNowMs() < g_retryAtMs.load(std::memory_order_acquire))
            return false;

        // Backoff ran out: the first caller to win this exchange is the probe.
        int expected = LLM_UNAVAILABLE;
        if (g_availability.compare_exchange_strong(expected, LLM_PROBING, std::memory_order_acq_rel))
            return true;

        return expected == LLM_AVAILABLE;
    }

    void LlmReportReachable()
    {
        if (g_availability.exchange(LLM_AVAILABLE, std::memory_order_acq_rel) != LLM_AVAILABLE)
            sLog.outString("[LLM_BEHAVIOR] endpoint is available again");
    }

    void LlmReportFailure(const char* reason, uint32_t backoffMinSeconds, uint32_t backoffMaxSeconds)
    {
        if (backoffMaxSeconds < backoffMinSeconds)
            backoffMaxSeconds = backoffMinSeconds;

        int64_t const now = LlmNowMs();

        // Spread inside [min, max] without touching the (per-thread) game
        // RNG from a worker thread.
        uint32_t const backoffSeconds = backoffMinSeconds + (backoffMaxSeconds > backoffMinSeconds ? uint32_t(now % int64_t(backoffMaxSeconds - backoffMinSeconds + 1)) : 0);

        g_retryAtMs.store(now + int64_t(backoffSeconds) * 1000, std::memory_order_release);

        if (g_availability.exchange(LLM_UNAVAILABLE, std::memory_order_acq_rel) == LLM_AVAILABLE)
            sLog.outError("[LLM_BEHAVIOR] endpoint unavailable (%s). Bots continue with native behavior; next attempt in %u seconds.", reason, backoffSeconds);
        else
            sLog.outDetail("[LLM_BEHAVIOR] endpoint still unavailable (%s); next attempt in %u seconds.", reason, backoffSeconds);
    }

    // Reports the outcome of one Post() when it goes out of scope. Failure is
    // the default, so every early return (and an exception) is counted and a
    // request that was the recovery probe can never leave the gate in PROBING.
    struct LlmOutcome
    {
        LlmOutcome(LlmBehaviorTransport::Result& result, const LlmBehaviorTransport::Limits& limits) : result(result), limits(limits) {}

        LlmBehaviorTransport::Result& result;
        const LlmBehaviorTransport::Limits& limits;
        bool reachable = false;
        const char* reason = "request failed";

        ~LlmOutcome()
        {
            result.sent = true;
            result.reachable = reachable;
            result.reason = reachable ? "" : reason;

            if (reachable)
                LlmReportReachable();
            else
                LlmReportFailure(reason, limits.backoffMinSeconds, limits.backoffMaxSeconds);
        }
    };

    // ---- sockets ---------------------------------------------------------
    // The socket stays non-blocking for its whole life. Every wait goes
    // through LlmWait() against a deadline, so no step can hang.

    void LlmCloseSocket(LlmSocket sock)
    {
#ifdef _WIN32
        closesocket(sock);
#else
        close(sock);
#endif
    }

    bool LlmSetNonBlocking(LlmSocket sock)
    {
#ifdef _WIN32
        u_long mode = 1;
        return ioctlsocket(sock, FIONBIO, &mode) == 0;
#else
        int const flags = fcntl(sock, F_GETFL, 0);
        return flags != -1 && fcntl(sock, F_SETFL, flags | O_NONBLOCK) != -1;
#endif
    }

    int LlmSocketError()
    {
#ifdef _WIN32
        return WSAGetLastError();
#else
        return errno;
#endif
    }

    bool LlmWouldBlock(int error)
    {
#ifdef _WIN32
        return error == WSAEWOULDBLOCK;
#else
        return error == EAGAIN || error == EWOULDBLOCK || error == EINTR;
#endif
    }

    bool LlmConnectInProgress(int error)
    {
#ifdef _WIN32
        return error == WSAEWOULDBLOCK;
#else
        return error == EINPROGRESS || error == EINTR;
#endif
    }

    // Waits until the socket is readable (or writable) or the deadline has
    // passed. False on the deadline.
    bool LlmWait(LlmSocket sock, bool forWrite, const LlmClock::time_point& deadline)
    {
        while (true)
        {
            auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - LlmClock::now()).count();
            if (remaining <= 0)
                return false;

#ifdef _WIN32
            fd_set sockets;
            FD_ZERO(&sockets);
            FD_SET(sock, &sockets);

            fd_set errors;
            FD_ZERO(&errors);
            FD_SET(sock, &errors);

            struct timeval timeout;
            timeout.tv_sec = long(remaining / 1000);
            timeout.tv_usec = long((remaining % 1000) * 1000);

            int const ready = select(0, forWrite ? nullptr : &sockets, forWrite ? &sockets : nullptr, &errors, &timeout);
            if (ready > 0)
                return true;

            if (ready == 0)
                return false;

            if (WSAGetLastError() != WSAEINTR)
                return false;
#else
            struct pollfd descriptor;
            descriptor.fd = sock;
            descriptor.events = forWrite ? POLLOUT : POLLIN;
            descriptor.revents = 0;

            int const ready = poll(&descriptor, 1, int(std::min<long long>(remaining, 60 * 1000)));
            if (ready > 0)
                return true;

            if (ready < 0 && errno != EINTR)
                return false;
#endif
        }
    }

    bool LlmConnect(LlmSocket sock, const struct sockaddr* address, int addressLength, const LlmClock::time_point& deadline)
    {
        if (!LlmSetNonBlocking(sock))
            return false;

        if (connect(sock, address, addressLength) == 0)
            return true;

        if (!LlmConnectInProgress(LlmSocketError()))
            return false;

        if (!LlmWait(sock, true, deadline))
            return false;

        int socketError = 0;
#ifdef _WIN32
        int length = sizeof(socketError);
        if (getsockopt(sock, SOL_SOCKET, SO_ERROR, (char*)&socketError, &length) != 0)
            return false;
#else
        socklen_t length = sizeof(socketError);
        if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &socketError, &length) != 0)
            return false;
#endif

        return socketError == 0;
    }

    // Owns everything one request opens; released on every way out of Post().
    struct LlmConnection
    {
        LlmSocket sock = LLM_NO_SOCKET;
        SSL_CTX* context = nullptr;
        SSL* ssl = nullptr;
        bool handshakeDone = false;
#ifdef _WIN32
        bool winsockStarted = false;
#endif

        ~LlmConnection()
        {
            if (ssl)
            {
                if (handshakeDone)
                    SSL_shutdown(ssl);

                SSL_free(ssl);
            }

            if (context)
                SSL_CTX_free(context);

            if (sock != LLM_NO_SOCKET)
                LlmCloseSocket(sock);

#ifdef _WIN32
            if (winsockStarted)
                WSACleanup();
#endif
        }
    };

    // Runs one OpenSSL call until it is done, waiting on the socket whenever
    // OpenSSL asks for it. Returns the call's last result (> 0 on success).
    template <class Call>
    int LlmSslRetry(LlmConnection& connection, const LlmClock::time_point& deadline, bool& timedOut, Call call)
    {
        while (true)
        {
            int const result = call();
            if (result > 0)
                return result;

            int const error = SSL_get_error(connection.ssl, result);
            if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE)
                return result;

            if (!LlmWait(connection.sock, error == SSL_ERROR_WANT_WRITE, deadline))
            {
                timedOut = true;
                return result;
            }
        }
    }

    bool LlmSendAll(LlmConnection& connection, const std::string& data, const LlmClock::time_point& deadline)
    {
        if (connection.ssl)
        {
            bool timedOut = false;
            return LlmSslRetry(connection, deadline, timedOut, [&] { return SSL_write(connection.ssl, data.data(), int(data.size())); }) > 0;
        }

#ifdef MSG_NOSIGNAL
        int const flags = MSG_NOSIGNAL;
#else
        int const flags = 0;
#endif

        size_t sent = 0;
        while (sent < data.size())
        {
            auto const written = send(connection.sock, data.data() + sent, int(data.size() - sent), flags);
            if (written > 0)
            {
                sent += size_t(written);
                continue;
            }

            if (!LlmWouldBlock(LlmSocketError()) || !LlmWait(connection.sock, true, deadline))
                return false;
        }

        return true;
    }

    // ---- HTTP ------------------------------------------------------------

    // Case-insensitive header lookup inside the header block. `value` gets
    // the text after the colon, without surrounding blanks.
    bool LlmHeader(const std::string& headers, const char* lowerName, std::string& value)
    {
        size_t const nameLength = strlen(lowerName);

        for (size_t lineStart = 0; lineStart < headers.size();)
        {
            size_t lineEnd = headers.find("\r\n", lineStart);
            if (lineEnd == std::string::npos)
                lineEnd = headers.size();

            if (lineEnd - lineStart > nameLength && headers[lineStart + nameLength] == ':')
            {
                bool match = true;
                for (size_t i = 0; i < nameLength && match; ++i)
                    match = (std::tolower((unsigned char)headers[lineStart + i]) == lowerName[i]);

                if (match)
                {
                    size_t first = lineStart + nameLength + 1;
                    while (first < lineEnd && headers[first] == ' ')
                        ++first;

                    size_t last = lineEnd;
                    while (last > first && headers[last - 1] == ' ')
                        --last;

                    value = headers.substr(first, last - first);
                    return true;
                }
            }

            lineStart = lineEnd + 2;
        }

        return false;
    }

    bool LlmContentLength(const std::string& headers, size_t& length)
    {
        std::string value;
        if (!LlmHeader(headers, "content-length", value) || value.empty())
            return false;

        length = 0;
        for (char c : value)
        {
            if (!std::isdigit((unsigned char)c))
                return false;

            length = length * 10 + size_t(c - '0');
        }

        return true;
    }

    bool LlmIsChunked(const std::string& headers)
    {
        std::string value;
        if (!LlmHeader(headers, "transfer-encoding", value))
            return false;

        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return value.find("chunked") != std::string::npos;
    }

    // Undoes "Transfer-Encoding: chunked". False when the body does not end
    // with the terminating zero-size chunk (truncated or malformed).
    bool LlmDecodeChunked(const std::string& raw, std::string& decoded)
    {
        decoded.clear();

        size_t position = 0;
        while (position < raw.size())
        {
            size_t const lineEnd = raw.find("\r\n", position);
            if (lineEnd == std::string::npos)
                return false;

            char* sizeEnd = nullptr;
            unsigned long const chunkSize = strtoul(raw.c_str() + position, &sizeEnd, 16);
            if (sizeEnd == raw.c_str() + position)
                return false;

            if (chunkSize == 0)
                return true;

            size_t const dataStart = lineEnd + 2;
            if (chunkSize > raw.size() || dataStart + chunkSize + 2 > raw.size())
                return false;

            decoded.append(raw, dataStart, chunkSize);
            position = dataStart + chunkSize + 2;
        }

        return false;
    }

    std::once_flag g_sslInitialized;
}

bool LlmBehaviorTransport::IsAvailable()
{
    return g_availability.load(std::memory_order_acquire) == LLM_AVAILABLE;
}

bool LlmBehaviorTransport::CanRequest()
{
    int const state = g_availability.load(std::memory_order_acquire);

    if (state == LLM_AVAILABLE)
        return true;

    if (state == LLM_PROBING)
        return false;

    return LlmNowMs() >= g_retryAtMs.load(std::memory_order_acquire);
}

std::string LlmBehaviorTransport::Post(const Endpoint& endpoint, const std::string& body, const Limits& limits, Result& result)
{
    result = Result();

    // The LLM is optional. While the endpoint is in backoff nothing is sent.
    if (!LlmBeginRequest())
    {
        result.reason = "endpoint in backoff";
        return {};
    }

    LlmOutcome outcome(result, limits);
    LlmConnection connection;

#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
    {
        outcome.reason = "WSAStartup failed";
        return {};
    }
    connection.winsockStarted = true;
#endif

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* addresses = nullptr;
    std::string const port = std::to_string(endpoint.port);

    if (getaddrinfo(endpoint.hostname.c_str(), port.c_str(), &hints, &addresses) != 0 || !addresses)
    {
        outcome.reason = "hostname not resolved";
        return {};
    }

    // One deadline for the TCP connect and the TLS handshake together.
    LlmClock::time_point const connectDeadline = LlmClock::now() + std::chrono::seconds(std::max<uint32_t>(1, limits.connectTimeoutSeconds));

    for (struct addrinfo* address = addresses; address && connection.sock == LLM_NO_SOCKET; address = address->ai_next)
    {
        LlmSocket const sock = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
#ifdef _WIN32
        if (sock == INVALID_SOCKET)
            continue;
#else
        if (sock < 0)
            continue;
#endif

        if (LlmConnect(sock, address->ai_addr, int(address->ai_addrlen), connectDeadline))
            connection.sock = sock;
        else
            LlmCloseSocket(sock);
    }

    freeaddrinfo(addresses);

    if (connection.sock == LLM_NO_SOCKET)
    {
        outcome.reason = "connection failed";
        return {};
    }

    if (endpoint.https)
    {
        std::call_once(g_sslInitialized, []
        {
            SSL_library_init();
            SSL_load_error_strings();
        });

        connection.context = SSL_CTX_new(TLS_client_method());
        if (connection.context)
        {
            SSL_CTX_set_options(connection.context, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3);
            connection.ssl = SSL_new(connection.context);
        }

        if (!connection.ssl)
        {
            outcome.reason = "TLS setup failed";
            return {};
        }

        SSL_set_tlsext_host_name(connection.ssl, endpoint.hostname.c_str());
        SSL_set_fd(connection.ssl, int(connection.sock));

        bool timedOut = false;
        if (LlmSslRetry(connection, connectDeadline, timedOut, [&] { return SSL_connect(connection.ssl); }) <= 0)
        {
            outcome.reason = "TLS handshake failed";
            return {};
        }

        connection.handshakeDone = true;
    }

    // Everything after the connect has to fit in the request timeout.
    LlmClock::time_point const deadline = LlmClock::now() + std::chrono::milliseconds(std::max<uint32_t>(1, limits.timeoutMs));

    std::ostringstream request;
    request << "POST " << endpoint.path << " HTTP/1.1\r\n"
            << "Host: " << endpoint.hostname << "\r\n"
            << "Content-Type: application/json\r\n"
            << "Accept: application/json\r\n"
            << "Connection: close\r\n";

    if (!endpoint.apiKey.empty())
        request << "Authorization: Bearer " << endpoint.apiKey << "\r\n";

    request << "Content-Length: " << body.size() << "\r\n"
            << "\r\n"
            << body;

    if (!LlmSendAll(connection, request.str(), deadline))
    {
        outcome.reason = "sending the request failed";
        return {};
    }

    // Read until the announced length is in, the peer closes, or the deadline.
    std::string response;
    size_t headerEnd = std::string::npos;
    size_t contentLength = 0;
    bool hasContentLength = false;
    bool chunked = false;
    bool lengthComplete = false;
    bool peerClosed = false;
    bool timedOut = false;

    char buffer[4096];

    while (response.size() < LLM_MAX_RESPONSE_BYTES)
    {
        int received = 0;

        if (connection.ssl)
        {
            received = LlmSslRetry(connection, deadline, timedOut, [&] { return SSL_read(connection.ssl, buffer, int(sizeof(buffer))); });
            if (received <= 0)
            {
                // Not a timeout: the stream ended. Many servers close without
                // a TLS close_notify, so every end counts as "closed"; a body
                // cut short is still caught by the length check below.
                peerClosed = !timedOut;
                break;
            }
        }
        else
        {
            received = int(recv(connection.sock, buffer, int(sizeof(buffer)), 0));
            if (received == 0)
            {
                peerClosed = true;
                break;
            }

            if (received < 0)
            {
                if (!LlmWouldBlock(LlmSocketError()))
                    break;

                if (!LlmWait(connection.sock, false, deadline))
                {
                    timedOut = true;
                    break;
                }

                continue;
            }
        }

        response.append(buffer, size_t(received));

        if (headerEnd == std::string::npos)
        {
            headerEnd = response.find("\r\n\r\n");
            if (headerEnd != std::string::npos)
            {
                std::string const headers = response.substr(0, headerEnd);
                hasContentLength = LlmContentLength(headers, contentLength);
                chunked = !hasContentLength && LlmIsChunked(headers);
            }
        }

        if (hasContentLength && response.size() - (headerEnd + 4) >= contentLength)
        {
            lengthComplete = true;
            break;
        }
    }

    if (response.size() >= LLM_MAX_RESPONSE_BYTES)
    {
        outcome.reason = "response too large";
        return {};
    }

    if (response.empty())
    {
        outcome.reason = timedOut ? "no response before the timeout" : "empty response";
        return {};
    }

    if (response.compare(0, 5, "HTTP/") != 0 || headerEnd == std::string::npos)
    {
        outcome.reason = timedOut ? "response headers not received before the timeout" : "malformed HTTP response";
        return {};
    }

    // "HTTP/1.1 200 OK"
    int status = 0;
    size_t const statusPosition = response.find(' ');
    if (statusPosition != std::string::npos && statusPosition < headerEnd)
        status = atoi(response.c_str() + statusPosition + 1);

    std::string responseBody = response.substr(headerEnd + 4);

    if (hasContentLength)
    {
        if (!lengthComplete)
        {
            outcome.reason = timedOut ? "response not complete before the timeout" : "connection lost before the response was complete";
            return {};
        }

        responseBody.resize(contentLength);
    }
    else
    {
        if (!peerClosed)
        {
            outcome.reason = timedOut ? "response not complete before the timeout" : "connection lost before the response was complete";
            return {};
        }

        if (chunked)
        {
            std::string decoded;
            if (!LlmDecodeChunked(responseBody, decoded))
            {
                outcome.reason = "connection lost before the response was complete";
                return {};
            }

            responseBody.swap(decoded);
        }
    }

    // 400/413/422: the endpoint answered and rejected this particular
    // request body. That is not an availability problem.
    if ((status >= 200 && status < 300) || status == 400 || status == 413 || status == 422)
    {
        outcome.reachable = true;
        return responseBody;
    }

    outcome.reason = "HTTP error status";
    return {};
}
