#ifndef _PLAYERBOT_MEMPALACE_INTERFACE_H
#define _PLAYERBOT_MEMPALACE_INTERFACE_H

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class PlayerbotMemPalaceInterface
{
public:
    static PlayerbotMemPalaceInterface& Instance();

    ~PlayerbotMemPalaceInterface();

    // Returns prompt-ready episodic memories. MemPalace transport/protocol
    // failures are treated as "no episodic memory available".
    std::vector<std::string> Search(uint64_t botGuid, uint64_t subjectGuid,
                                    const std::string& query);

    // Kept for diagnostics and protocol-level testing.
    std::string SearchRaw(uint64_t botGuid, uint64_t subjectGuid,
                          const std::string& query);

    // Non-blocking for the caller. The actual HTTP write is handled by
    // one bounded background worker.
    void QueueStore(uint64_t botGuid, uint64_t subjectGuid,
                    const std::string& content);

    static std::string BuildSourceFile(uint64_t botGuid, uint64_t subjectGuid);
    static std::string BuildScopePrefix(uint64_t botGuid, uint64_t subjectGuid);

private:
    PlayerbotMemPalaceInterface();
    PlayerbotMemPalaceInterface(const PlayerbotMemPalaceInterface&) = delete;
    PlayerbotMemPalaceInterface& operator=(const PlayerbotMemPalaceInterface&) = delete;

public:
    // Internal transport value type; contains no game-object pointers.
    struct Endpoint
    {
        std::string hostname;
        std::string path;
        int port = 0;
        bool https = false;
    };

private:
    struct StoreRequest
    {
        Endpoint endpoint;
        std::string token;
        uint32_t timeoutSeconds = 0;
        std::string body;
    };

    static std::string EscapeJson(const std::string& input);
    static std::string BuildToolCall(const std::string& toolName,
                                     const std::string& argumentsJson);

    static bool PostJson(const Endpoint& endpoint,
                         const std::string& token,
                         const std::string& body,
                         uint32_t timeoutSeconds,
                         std::string& responseBody);

    void WorkerLoop();

private:
    static constexpr size_t MAX_PENDING_STORES = 256;

    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::deque<StoreRequest> storeQueue;
    bool stopping = false;
    std::thread storeWorker;
};

#define sPlayerbotMemPalaceInterface PlayerbotMemPalaceInterface::Instance()

#endif
