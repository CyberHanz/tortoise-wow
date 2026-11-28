#pragma once
// AI_BATCH_PROFILE_20261105: light exclusive-wall profiler for one idle-AI batch.
// AI_BATCH_PROFILE_20261105 value-top: fixed-slot exclusive VALUE name totals.
// Header-only; TLS is a function-local static pointer (one per process, all TUs).
// No per-bot logging, no shared maps, no locks on the Scope hot path.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <time.h>

namespace BgAi
{
enum class Cat : uint8_t { Path = 0, Action, Trigger, Value, Other, Count };

inline constexpr unsigned kCatCount = unsigned(Cat::Count);
inline constexpr unsigned kBatchNameSlots = 32;   // per-batch fixed table
inline constexpr unsigned kMinuteNameSlots = 48;  // owner minute merge table
inline constexpr unsigned kTopN = 10;
inline constexpr unsigned kNameCap = 48;          // incl. NUL

struct NameSlot
{
    char name[kNameCap] = {};
    uint64_t wall_ns = 0;
    uint64_t n = 0;
    uint8_t used = 0;
};

enum class TargetScanVariant : unsigned { Plain, NoLos, Qualified, Count };
inline constexpr char const* kTargetScanNames[] = {"plain", "no_los", "qualified"};
inline constexpr unsigned kTargetScanVariants = unsigned(TargetScanVariant::Count);
static_assert(sizeof(kTargetScanNames) / sizeof(kTargetScanNames[0]) == kTargetScanVariants);

struct TargetScanStats
{
    uint64_t scans = 0, calc_ns = 0, scan_ns = 0, validation_ns = 0, candidates = 0;
    uint64_t first = 0, repeat = 0, repeat_match = 0, repeat_mismatch = 0;
    uint64_t repeat_ns = 0, mismatch_ns = 0, outside_window = 0, overflow = 0;

    void Add(TargetScanStats const& other)
    {
        scans += other.scans;
        calc_ns += other.calc_ns;
        scan_ns += other.scan_ns;
        validation_ns += other.validation_ns;
        candidates += other.candidates;
        first += other.first;
        repeat += other.repeat;
        repeat_match += other.repeat_match;
        repeat_mismatch += other.repeat_mismatch;
        repeat_ns += other.repeat_ns;
        mismatch_ns += other.mismatch_ns;
        outside_window += other.outside_window;
        overflow += other.overflow;
    }
};

inline std::atomic<bool> targetScanDiagEnabled{false};

struct BatchResult
{
    uint64_t wall_ns[kCatCount] = {};
    uint64_t n[kCatCount] = {};
    uint64_t worker_elapsed_ns = 0;
    uint64_t worker_cpu_ns = 0;
    uint64_t queue_wait_ns = 0;
    uint64_t join_block_ns = 0;
    uint32_t batches = 0;
    uint8_t  cpu_valid = 0;
    uint8_t  ran_inline = 0;
    NameSlot names[kBatchNameSlots] = {};
    TargetScanStats targetScans[kTargetScanVariants];
};

inline std::atomic<bool>& EnabledFlag()
{
    static std::atomic<bool> enabled{false};
    return enabled;
}

inline bool IsEnabled() { return EnabledFlag().load(std::memory_order_relaxed); }
inline void SetEnabled(bool on) { EnabledFlag().store(on, std::memory_order_relaxed); }

inline uint64_t SteadyNs()
{
    using clock = std::chrono::steady_clock;
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now().time_since_epoch()).count());
}

inline bool ThreadCpuNs(uint64_t& out)
{
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec ts{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0)
        return false;
    out = uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
    return true;
#else
    (void)out;
    return false;
#endif
}

inline void CopyName(char dst[kNameCap], char const* src)
{
    if (!src) src = "?";
    unsigned i = 0;
    for (; i + 1 < kNameCap && src[i]; ++i)
        dst[i] = src[i];
    dst[i] = 0;
}

inline bool NameEq(char const* a, char const* b)
{
    return std::strcmp(a, b) == 0;
}

inline void AddNameNs(NameSlot* slots, unsigned cap, char const* name, uint64_t dt, uint64_t hits)
{
    if (!name || !*name || (!dt && !hits))
        return;
    int found = -1, empty = -1, cold = 0;
    for (unsigned i = 0; i < cap; ++i)
    {
        if (!slots[i].used)
        {
            if (empty < 0) empty = int(i);
            continue;
        }
        if (NameEq(slots[i].name, name))
        {
            found = int(i);
            break;
        }
        if (slots[i].wall_ns < slots[cold].wall_ns)
            cold = int(i);
    }
    int idx = found;
    if (idx < 0)
        idx = empty >= 0 ? empty : cold;
    if (found < 0)
    {
        CopyName(slots[idx].name, name);
        slots[idx].used = 1;
        if (empty < 0 && cold == idx)
        {
            // Replacing coldest: reset then add this sample.
            slots[idx].wall_ns = 0;
            slots[idx].n = 0;
        }
    }
    slots[idx].wall_ns += dt;
    slots[idx].n += hits;
}

struct Frame
{
    Cat cat;
    uint64_t start_ns;
    Frame* prev;
    uint8_t has_name = 0;
    char name[kNameCap] = {};
};

struct Batch
{
    bool active = false;
    uint64_t wall_ns[kCatCount] = {};
    uint64_t n[kCatCount] = {};
    uint64_t open_start_ns = 0;
    Cat open_cat = Cat::Other;
    unsigned depth = 0;
    Frame* top = nullptr;
    uint64_t t_submit_ns = 0;
    uint64_t t_start_ns = 0;
    uint64_t t_end_ns = 0;
    uint64_t cpu_start_ns = 0;
    uint64_t cpu_end_ns = 0;
    uint8_t cpu_ok_start = 0;
    uint8_t cpu_ok_end = 0;
    std::thread::id submitter{};
    NameSlot names[kBatchNameSlots] = {};
    TargetScanStats targetScans[kTargetScanVariants];
};

inline Batch*& Tls()
{
    static thread_local Batch* cur = nullptr;
    return cur;
}

inline Batch* Current() { return Tls(); }

inline void AccrueTo(Batch& b, Cat cat, uint64_t now)
{
    if (!b.depth)
        return;
    uint64_t const dt = now - b.open_start_ns;
    b.wall_ns[unsigned(cat)] += dt;
    // AI_BATCH_PROFILE_20261105 value-top: exclusive VALUE wall -> innermost name.
    if (cat == Cat::Value && b.top && b.top->has_name && dt)
        AddNameNs(b.names, kBatchNameSlots, b.top->name, dt, 0);
    b.open_start_ns = now;
}

struct Scope
{
    Scope(Cat cat) : batch(Current())
    {
        if (!batch || !batch->active)
        {
            batch = nullptr;
            return;
        }
        uint64_t const now = SteadyNs();
        if (batch->depth)
            AccrueTo(*batch, batch->open_cat, now);
        frame.cat = cat;
        frame.start_ns = now;
        frame.prev = batch->top;
        frame.has_name = 0;
        batch->top = &frame;
        batch->open_cat = cat;
        batch->open_start_ns = now;
        ++batch->depth;
        ++batch->n[unsigned(cat)];
    }

    // Named VALUE scope: same exclusive stack as Scope(Value), plus name table.
    Scope(Cat cat, char const* valueName) : batch(Current())
    {
        if (!batch || !batch->active)
        {
            batch = nullptr;
            return;
        }
        uint64_t const now = SteadyNs();
        if (batch->depth)
            AccrueTo(*batch, batch->open_cat, now);
        frame.cat = cat;
        frame.start_ns = now;
        frame.prev = batch->top;
        frame.has_name = (cat == Cat::Value && valueName && valueName[0]) ? 1 : 0;
        if (frame.has_name)
            CopyName(frame.name, valueName);
        batch->top = &frame;
        batch->open_cat = cat;
        batch->open_start_ns = now;
        ++batch->depth;
        ++batch->n[unsigned(cat)];
        if (frame.has_name)
            AddNameNs(batch->names, kBatchNameSlots, frame.name, 0, 1);
    }

    ~Scope()
    {
        if (!batch)
            return;
        uint64_t const now = SteadyNs();
        AccrueTo(*batch, batch->open_cat, now);
        if (batch->top == &frame)
            batch->top = frame.prev;
        --batch->depth;
        if (batch->depth)
        {
            batch->open_cat = batch->top->cat;
            batch->open_start_ns = now;
        }
    }

    Scope(Scope const&) = delete;
    Scope& operator=(Scope const&) = delete;

private:
    Batch* batch;
    Frame frame{};
};

// Convenience: ValueScope("foo") == Scope(Cat::Value, "foo")
struct ValueScope
{
    explicit ValueScope(char const* name) : scope(Cat::Value, name) {}
    explicit ValueScope(std::string const& name) : scope(Cat::Value, name.c_str()) {}
    ValueScope(ValueScope const&) = delete;
    ValueScope& operator=(ValueScope const&) = delete;
private:
    Scope scope;
};

class BatchGuard
{
public:
    BatchGuard(BatchResult* result, uint64_t submit_ns, std::thread::id submitter)
        : previous(Tls()), out(result)
    {
        local = {};
        local.active = result != nullptr && IsEnabled();
        Tls() = local.active ? &local : nullptr;
        if (!local.active)
            return;
        local.t_submit_ns = submit_ns;
        local.submitter = submitter;
        local.t_start_ns = SteadyNs();
        uint64_t cpu = 0;
        local.cpu_ok_start = ThreadCpuNs(cpu) ? 1 : 0;
        local.cpu_start_ns = cpu;
        local.open_cat = Cat::Other;
        local.open_start_ns = local.t_start_ns;
        local.depth = 0;
    }

    ~BatchGuard()
    {
        Tls() = previous;
        if (!local.active)
            return;
        uint64_t const now = SteadyNs();
        local.t_end_ns = now;
        if (local.depth)
            AccrueTo(local, local.open_cat, now);
        uint64_t cpu = 0;
        local.cpu_ok_end = ThreadCpuNs(cpu) ? 1 : 0;
        local.cpu_end_ns = cpu;
        if (out)
            Fill(*out, local);
    }

    BatchGuard(BatchGuard const&) = delete;
    BatchGuard& operator=(BatchGuard const&) = delete;

private:
    static void Fill(BatchResult& o, Batch const& b)
    {
        o = {};
        o.batches = 1;
        o.ran_inline = (std::this_thread::get_id() == b.submitter) ? 1 : 0;
        o.worker_elapsed_ns = b.t_end_ns - b.t_start_ns;
        if (o.ran_inline)
            o.queue_wait_ns = 0;
        else if (b.t_start_ns >= b.t_submit_ns)
            o.queue_wait_ns = b.t_start_ns - b.t_submit_ns;
        o.cpu_valid = (b.cpu_ok_start && b.cpu_ok_end) ? 1 : 0;
        if (o.cpu_valid && b.cpu_end_ns >= b.cpu_start_ns)
            o.worker_cpu_ns = b.cpu_end_ns - b.cpu_start_ns;

        uint64_t categorized = 0;
        for (unsigned i = 0; i < kCatCount; ++i)
        {
            if (Cat(i) == Cat::Other)
                continue;
            o.wall_ns[i] = b.wall_ns[i];
            o.n[i] = b.n[i];
            categorized += b.wall_ns[i];
        }
        o.n[unsigned(Cat::Other)] = 0;
        o.wall_ns[unsigned(Cat::Other)] =
            (categorized <= o.worker_elapsed_ns) ? (o.worker_elapsed_ns - categorized) : 0;
        for (unsigned i = 0; i < kBatchNameSlots; ++i)
            o.names[i] = b.names[i];
        for (unsigned i = 0; i < kTargetScanVariants; ++i)
            o.targetScans[i] = b.targetScans[i];
    }

    Batch* previous;
    BatchResult* out;
    Batch local;
};

struct MinuteAgg
{
    uint64_t wall_ns[kCatCount] = {};
    uint64_t n[kCatCount] = {};
    uint64_t worker_elapsed_ns = 0;
    uint64_t worker_cpu_ns = 0;
    uint64_t queue_wait_ns = 0;
    uint64_t join_block_ns = 0;
    uint64_t batches_profiled = 0;
    uint64_t batches_cpu_ok = 0;
    uint64_t batches_inline = 0;
    NameSlot names[kMinuteNameSlots] = {};
    TargetScanStats targetScans[kTargetScanVariants];

    void Add(BatchResult const& r, uint64_t join_ns)
    {
        if (!r.batches)
            return;
        for (unsigned i = 0; i < kCatCount; ++i)
        {
            wall_ns[i] += r.wall_ns[i];
            n[i] += r.n[i];
        }
        worker_elapsed_ns += r.worker_elapsed_ns;
        queue_wait_ns += r.queue_wait_ns;
        join_block_ns += join_ns;
        ++batches_profiled;
        if (r.cpu_valid)
        {
            worker_cpu_ns += r.worker_cpu_ns;
            ++batches_cpu_ok;
        }
        if (r.ran_inline)
            ++batches_inline;
        for (unsigned i = 0; i < kTargetScanVariants; ++i)
            if (r.targetScans[i].scans)
                targetScans[i].Add(r.targetScans[i]);
        for (unsigned i = 0; i < kBatchNameSlots; ++i)
        {
            if (!r.names[i].used)
                continue;
            AddNameNs(names, kMinuteNameSlots, r.names[i].name, r.names[i].wall_ns, r.names[i].n);
        }
    }

    // Fills out[0..kTopN) with highest wall_ns first; returns count filled.
    unsigned TopValues(NameSlot out[kTopN]) const
    {
        NameSlot tmp[kMinuteNameSlots];
        unsigned m = 0;
        for (unsigned i = 0; i < kMinuteNameSlots; ++i)
        {
            if (!names[i].used)
                continue;
            tmp[m++] = names[i];
        }
        // Simple selection of top kTopN (no heap alloc).
        unsigned filled = 0;
        for (unsigned t = 0; t < kTopN && t < m; ++t)
        {
            unsigned best = t;
            for (unsigned i = t + 1; i < m; ++i)
                if (tmp[i].wall_ns > tmp[best].wall_ns)
                    best = i;
            if (best != t)
            {
                NameSlot sw = tmp[t];
                tmp[t] = tmp[best];
                tmp[best] = sw;
            }
            out[filled++] = tmp[t];
        }
        for (unsigned i = filled; i < kTopN; ++i)
            out[i] = {};
        return filled;
    }

    void Reset() { *this = MinuteAgg(); }
};

} // namespace BgAi

