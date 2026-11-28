#pragma once

#include <cstdint>
#include <string>

// The LLM behavior director's own connection to its endpoint.
//
// Deliberately separate from the chat client (PlayerbotLLMInterface): the
// director needs a bounded connect, a hard deadline and an availability gate
// with backoff, and none of that may change how chat requests behave. Chat
// code does not use anything in here, and nothing in here is reached unless
// AiPlayerbot.LlmBehavior.Enable is set.
namespace LlmBehaviorTransport
{
    // Value type: no configuration is read on the worker thread.
    struct Endpoint
    {
        std::string hostname;
        std::string path;
        int port = 0;
        bool https = false;
        std::string apiKey;
    };

    struct Limits
    {
        uint32_t connectTimeoutSeconds = 3;   // TCP connect and TLS handshake
        uint32_t timeoutMs = 8000;            // whole exchange after the connect
        uint32_t backoffMinSeconds = 30;      // after a failure nothing is sent for a
        uint32_t backoffMaxSeconds = 60;      // time between these two
    };

    struct Result
    {
        bool sent = false;        // false: the backoff was active, nothing went out
        bool reachable = false;   // the endpoint answered with a usable HTTP response
        const char* reason = "";  // static text, why it is not reachable
    };

    // Availability gate. Both are a couple of atomic loads: no lock, no I/O,
    // safe on a bot/map tick thread.
    //
    // IsAvailable(): the last request got a usable answer. False from the
    // first failed request until a later probe succeeds.
    //
    // CanRequest(): sending is worthwhile now -- the endpoint is available,
    // or the backoff has run out and the next Post() may act as the single
    // recovery probe.
    bool IsAvailable();
    bool CanRequest();

    // One HTTP POST. Blocking: worker threads only, never a tick thread.
    // Returns the response body (empty when there is none). While the
    // backoff is active it returns at once without sending.
    std::string Post(const Endpoint& endpoint, const std::string& body, const Limits& limits, Result& result);
}
