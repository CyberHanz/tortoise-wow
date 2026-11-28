// Executes the production send, serialization, partial-write and queue bodies.
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <deque>
#include <iostream>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <sys/types.h>
#endif

using uint8 = uint8_t;
using uint16 = uint16_t;
using ACE_HANDLE = int;
constexpr ACE_HANDLE ACE_INVALID_HANDLE = -1;
#ifdef _WIN32
using ssize_t = std::ptrdiff_t;
constexpr int WSAEWOULDBLOCK = EWOULDBLOCK;
int WSAGetLastError() { return errno; }
#endif

static void Check(bool condition) { if (!condition) std::abort(); }
namespace WorkMetrics
{
enum Kind { SocketQueue };
struct Probe { explicit Probe(Kind) {} };
}
struct TestLog { void outError(char const*) {} } sLog;
bool failAllocation = false;
#define ACE_ASSERT assert
#define ACE_NOTREACHED(result) result
#define ACE_NEW_RETURN(pointer, expression, failure) \
    do { if (failAllocation) { failAllocation = false; return failure; } pointer = new expression; } while (false)

struct WorldPacket
{
    uint16 opcode;
    std::vector<uint8> payload;
    WorldPacket(uint16 id, size_t bytes) : opcode(id), payload(bytes, uint8(id)) {}
    size_t size() const { return payload.size(); }
    bool empty() const { return payload.empty(); }
    uint8 const* contents() const { return payload.data(); }
    uint16 GetOpcode() const { return opcode; }
};
struct ServerPktHeader { uint16 size, cmd; };
void EndianConvert(uint16&) {}
void EndianConvertReverse(uint16& value) { value = uint16((value >> 8) | (value << 8)); }

struct PacketQueue
{
    std::deque<WorldPacket*> packets;
    bool rejectTail = false;
    bool is_empty() const { return packets.empty(); }
    int enqueue_tail(WorldPacket* packet)
    {
        if (rejectTail) return -1;
        packets.push_back(packet);
        return 0;
    }
    int enqueue_head(WorldPacket* packet) { packets.push_front(packet); return 0; }
    int dequeue_head(WorldPacket*& packet)
    {
        if (packets.empty()) return -1;
        packet = packets.front();
        packets.pop_front();
        return 0;
    }
    ~PacketQueue() { for (auto* packet : packets) delete packet; }
};
struct OutputBuffer
{
    size_t capacity, readOffset = 0;
    std::vector<char> bytes;
    explicit OutputBuffer(size_t size) : capacity(size) {}
    size_t space() const { return capacity - bytes.size(); }
    size_t length() const { return bytes.size() - readOffset; }
    char const* rd_ptr() const { return bytes.data() + readOffset; }
    void rd_ptr(size_t count) { readOffset += count; }
    void reset() { bytes.clear(); readOffset = 0; }
    void crunch() { bytes.erase(bytes.begin(), bytes.begin() + readOffset); readOffset = 0; }
    int copy(char const* data, size_t count)
    {
        if (count > space()) return -1;
        bytes.insert(bytes.end(), data, data + count);
        return 0;
    }
};
struct TestCrypt
{
    uint8 sequence = 0;
    unsigned headers = 0;
    void EncryptSend(uint8* bytes, size_t count)
    {
        ++headers;
        for (size_t i = 0; i < count; ++i) bytes[i] ^= ++sequence;
    }
};
struct TestPeer
{
    size_t writeLimit = std::numeric_limits<size_t>::max();
    bool wouldBlock = false;
    std::vector<uint8> stream;
    ssize_t send(char const* bytes, size_t count, int = 0)
    {
        if (wouldBlock) { errno = EWOULDBLOCK; return -1; }
        size_t written = std::min(count, writeLimit);
        stream.insert(stream.end(), bytes, bytes + written);
        return ssize_t(written);
    }
};
struct Session {};
class Socket;
template<class SessionType, class SocketName, class Crypt>
class MangosSocket
{
public:
    using GuardType = std::unique_lock<std::mutex>;
    std::mutex m_OutBufferLock;
    bool closing_ = false, m_OutActive = false;
    OutputBuffer buffer;
    OutputBuffer* m_OutBuffer;
    PacketQueue m_PacketQueue;
    Crypt m_Crypt;
    TestPeer testPeer;
    explicit MangosSocket(size_t capacity) : buffer(capacity), m_OutBuffer(&buffer) {}
    TestPeer& peer() { return testPeer; }
    int schedule_wakeup_output(GuardType&) { m_OutActive = true; return 0; }
    int cancel_wakeup_output(GuardType&) { m_OutActive = false; return 0; }
    int SendPacket(WorldPacket const&);
    int iSendPacket(WorldPacket const&);
    bool iFlushPacketQueue();
    int handle_output(ACE_HANDLE = ACE_INVALID_HANDLE);
    bool Pending()
    {
        GuardType lock(m_OutBufferLock);
        return buffer.length() || !m_PacketQueue.is_empty();
    }
};
class Socket : public MangosSocket<Session, Socket, TestCrypt>
{
public:
    using MangosSocket::MangosSocket;
    void Drain() { while (Pending()) Check(handle_output() == 0); }
};

#include "NativeSocketSend.inc"
#include "NativeSocketOutput.inc"
#include "NativeSocketSerialize.inc"

std::vector<uint16> Decode(std::vector<uint8> const& stream)
{
    std::vector<uint16> ids;
    size_t offset = 0;
    uint8 sequence = 0;
    while (offset < stream.size())
    {
        Check(stream.size() - offset >= sizeof(ServerPktHeader));
        ServerPktHeader header;
        std::memcpy(&header, stream.data() + offset, sizeof(header));
        auto* bytes = reinterpret_cast<uint8*>(&header);
        for (size_t i = 0; i < sizeof(header); ++i) bytes[i] ^= ++sequence;
        EndianConvertReverse(header.size);
        Check(header.size >= 2);
        offset += sizeof(header);
        size_t payloadSize = header.size - 2;
        Check(payloadSize <= stream.size() - offset);
        for (size_t i = 0; i < payloadSize; ++i) Check(stream[offset + i] == uint8(header.cmd));
        offset += payloadSize;
        ids.push_back(header.cmd);
    }
    return ids;
}

int main()
{
    for (size_t writeLimit : {size_t(5), size_t(32)})
    {
        Socket socket(32);
        socket.testPeer.writeLimit = writeLimit;
        Check(socket.SendPacket(WorldPacket(1, 20)) == 0); // 8 bytes remain
        Check(socket.SendPacket(WorldPacket(2, 16)) == 0); // must queue
        Check(socket.SendPacket(WorldPacket(3, 0)) == 0);  // fits, must also queue
        Check(socket.m_Crypt.headers == 1);              // queued headers aren't encrypted yet
        socket.testPeer.wouldBlock = true;
        Check(socket.handle_output() == 0 && socket.buffer.length() == 24);
        socket.testPeer.wouldBlock = false;
        Check(socket.handle_output() == 0);
        Check(socket.SendPacket(WorldPacket(4, 1)) == 0); // also after partial write/crunch
        socket.Drain();
        Check(Decode(socket.testPeer.stream) == std::vector<uint16>({1, 2, 3, 4}));
    }

    Socket queueHead(32);
    queueHead.testPeer.writeLimit = 7;
    Check(queueHead.SendPacket(WorldPacket(1, 20)) == 0);
    Check(queueHead.SendPacket(WorldPacket(2, 25)) == 0);
    Check(queueHead.SendPacket(WorldPacket(3, 25)) == 0);
    Check(queueHead.SendPacket(WorldPacket(4, 0)) == 0);
    queueHead.Drain(); // a flush must put the second large packet back at the head
    Check(Decode(queueHead.testPeer.stream) == std::vector<uint16>({1, 2, 3, 4}));

    Socket failures(32);
    Check(failures.SendPacket(WorldPacket(1, 20)) == 0);
    failAllocation = true;
    Check(failures.SendPacket(WorldPacket(2, 16)) == -1);
    failures.m_PacketQueue.rejectTail = true;
    Check(failures.SendPacket(WorldPacket(3, 16)) == -1);
    failures.closing_ = true;
    Check(failures.SendPacket(WorldPacket(4, 0)) == -1);
    Check(failures.m_Crypt.headers == 1);

    Socket concurrent(64);
    concurrent.testPeer.writeLimit = 7;
    std::atomic<bool> done{false};
    std::thread writer([&] {
        while (!done.load() || concurrent.Pending())
        {
            Check(concurrent.handle_output() == 0);
            std::this_thread::yield();
        }
    });
    std::vector<std::thread> producers;
    for (unsigned producer = 0; producer < 4; ++producer)
        producers.emplace_back([&, producer] {
            for (unsigned n = 0; n < 500; ++n)
                Check(concurrent.SendPacket(WorldPacket(uint16(producer * 1000 + n), n % 29)) == 0);
        });
    for (auto& producer : producers) producer.join();
    done = true;
    writer.join();
    auto ids = Decode(concurrent.testPeer.stream);
    Check(ids.size() == 2000);
    unsigned next[4]{};
    for (uint16 id : ids)
    {
        unsigned producer = id / 1000;
        Check(producer < 4 && id % 1000 == next[producer]++);
    }
    std::cout << "PASS: native FIFO, partial writes, stateful header serialization, failures and concurrent producers\n";
}
