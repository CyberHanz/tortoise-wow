// AI_VALUE_LOOKUP_20261113: correctness of the faster value-lookup path.
//   g++ -std=c++17 -O2 -Wall -Wextra -Werror -pthread -I<mod-playerbots>/src tests/AiValueLookupTest.cpp
//
// Covers
//   (1) value_key::Qualified == the old std::string(name) + "::" + param and
//       the old std::ostringstream << int32 (every boundary, 1M random ints);
//   (2) the overload set of AiObjectContext::GetValue/HasValue picks the same
//       (string vs int32) branch as the old one for every argument kind used;
//   (3) NamedObjectContext::Create (by reference) against a verbatim copy of
//       the old by-value Create: identical objects, creator calls, qualifiers,
//       created keys and estimatedCreatedBytes over 200k random operations
//       incl. Erase / EraseIf / Clear and unknown names (never retained);
//   (4) lookup, lazy creation, reuse (same pointer), re-creation after every
//       kind of removal, first-answering context wins in NamedObjectContextList;
//   (5) re-entrant creation (a creator that looks up another object in the
//       same context, recursive_mutex) and concurrent lookups.

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <locale>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

typedef std::int8_t int8;
typedef std::uint8_t uint8;
typedef std::int32_t int32;
typedef std::uint32_t uint32;
class PlayerbotAI;

#include "playerbot/AiValueKey.h"
#include "playerbot/strategy/NamedObjectContext.h"

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---------------------------------------------------------------- (1) keys
static std::string OldKey(const std::string& name, const std::string& param) { return std::string(name) + "::" + param; }
static std::string OldIntKey(const std::string& name, int32 param)
{
    std::ostringstream out; out << param;            // old AiObjectContext::GetValue(name, int32)
    return OldKey(name, out.str());
}

static std::string RandomText(std::mt19937& rng)
{
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz :-,{}0123456789";
    size_t const len = rng() % 48;                   // crosses the 15-char SSO boundary
    std::string s;
    for (size_t i = 0; i < len; ++i)
        s.push_back(alphabet[rng() % (sizeof(alphabet) - 1)]);
    return s;
}

static void TestKeys()
{
    std::mt19937 rng(1113);
    std::vector<std::string> fixed = { "", "a", "spell id", "friendly unit without aura", "x::y", "::", "item for spell",
        std::string(13, 'n'), std::string(14, 'n'), std::string(15, 'n'), std::string(16, 'n'), std::string(200, 'z') };
    for (auto const& n : fixed)
        for (auto const& p : fixed)
            CHECK(ai::value_key::Qualified(n, p) == OldKey(n, p));
    for (int i = 0; i < 200000; ++i)
    {
        std::string const n = RandomText(rng), p = RandomText(rng);
        CHECK(ai::value_key::Qualified(n, p) == OldKey(n, p));
    }
    std::vector<int32> ints = { 0, 1, -1, 9, 10, -10, 99, 100, 12345, -12345, INT32_MAX, INT32_MIN, INT32_MAX - 1, INT32_MIN + 1 };
    for (int32 v : ints)
        for (auto const& n : fixed)
            CHECK(ai::value_key::Qualified(n, v) == OldIntKey(n, v));
    for (int i = 0; i < 1000000; ++i)
    {
        int32 const v = int32(rng());
        CHECK(ai::value_key::Qualified("item for spell", v) == OldIntKey("item for spell", v));
    }
    // uint32 spell ids pass through the int32 overload (as before): same wrap.
    uint32 const big = 0xF0000001u;
    CHECK(ai::value_key::Qualified("spell", int32(big)) == OldIntKey("spell", int32(big)));
    // The old stream used the global locale; nothing in the tree changes it,
    // so it is the classic one, which this test also runs under.
    CHECK(std::locale() == std::locale::classic());
}

// ------------------------------------------------------- (2) overload set
// Same signatures as AiObjectContext (old and new); each returns which branch ran.
enum Branch { STR = 1, INT = 2 };
struct OldSet
{
    template<class T> Branch GetValue(const std::string&, const std::string&) { return STR; }
    template<class T> Branch GetValue(const std::string&, int32) { return INT; }
    Branch HasValue(const std::string&, const std::string&) { return STR; }
    Branch HasValue(const std::string&, int32) { return INT; }
};
struct NewSet
{
    template<class T> Branch GetValue(std::string_view, std::string_view) { return STR; }
    template<class T> Branch GetValue(std::string_view, int32) { return INT; }
    Branch HasValue(std::string_view, std::string_view) { return STR; }
    Branch HasValue(std::string_view, int32) { return INT; }
};

static void TestOverloads()
{
    OldSet o; NewSet n;
    std::string const name = "spell id", param = "fireball";
    char const* cname = "spell id"; char const* cparam = "fireball";
    uint32 const u32 = 133; uint8 const u8 = 3; int const i = -5; char const c = 'x'; bool const b = true;
    size_t const sz = 7; float const f = 2.5f; uint64_t const u64 = 99;
#define SAME(a, p) do { CHECK(o.GetValue<int>(a, p) == n.GetValue<int>(a, p)); CHECK(o.HasValue(a, p) == n.HasValue(a, p)); } while (0)
    SAME("spell id", "fireball"); SAME(name, param); SAME(cname, cparam); SAME(name, cparam); SAME("spell id", param);
    SAME(name, std::string("tmp")); SAME(name, name + "x");
    SAME(name, u32); SAME(name, u8); SAME(name, i); SAME(name, c); SAME(name, b); SAME(name, sz); SAME(name, f); SAME(name, u64);
    SAME("spell id", 0); SAME("spell id", 42); SAME(cname, u32);
#undef SAME
    CHECK(n.GetValue<int>(name, param) == STR);
    CHECK(n.GetValue<int>(name, u32) == INT);
}

// --------------------------------------------- test objects and the old Create
struct Obj : public ai::Qualified
{
    explicit Obj(int serial, std::string kind) : serial(serial), kind(std::move(kind)) {}
    virtual ~Obj() {}
    int serial;
    std::string kind;
    std::string GetQualifier() const { return qualifier; }
};

static std::atomic<int> g_serial{0};
static std::atomic<int> g_creatorCalls{0};

template <class Ctx>
static void RegisterCreators(Ctx& ctx, std::vector<std::string> const& kinds)
{
    for (auto const& k : kinds)
        ctx.AddCreator(k, [k](PlayerbotAI*) { ++g_creatorCalls; return new Obj(++g_serial, k); });
}

// The new context with the real code under test.
struct NewCtx : public ai::NamedObjectContext<Obj>
{
    void AddCreator(std::string const& k, std::function<Obj*(PlayerbotAI*)> f) { creators[k] = std::move(f); }
    std::set<std::string> Keys() { return GetCreated(); }
    Obj* At(std::string const& key) { auto it = created.find(key); return it == created.end() ? nullptr : it->second; }
};

// Verbatim copy of the pre-20261113 NamedObjectContext::Create (by value).
struct OldCtx : public ai::NamedObjectFactory<Obj>
{
    Obj* Create(std::string name, PlayerbotAI* ai)
    {
        std::lock_guard<std::recursive_mutex> lock(createdMutex);
        auto const existing = created.find(name);
        if (existing == created.end())
        {
            Obj* object = ai::NamedObjectFactory<Obj>::Create(name, ai);
            if (object)
            {
                estimatedCreatedBytes += sizeof(typename decltype(created)::value_type) +
                    3 * sizeof(void*) + name.capacity() + 1 + sizeof(Obj);
                created.emplace(std::move(name), object);
            }
            return object;
        }
        return existing->second;
    }
    void Erase(const std::string& name)
    {
        auto existing = created.find(name);
        if (existing != created.end())
        {
            estimatedCreatedBytes -= sizeof(typename decltype(created)::value_type) +
                3 * sizeof(void*) + existing->first.capacity() + 1 + (existing->second ? sizeof(Obj) : 0);
            delete existing->second;
            created.erase(existing);
        }
    }
    template <class P> void EraseIf(P p)
    {
        for (auto it = created.begin(); it != created.end();)
        {
            if (!p(it->first, it->second)) { ++it; continue; }
            estimatedCreatedBytes -= sizeof(typename decltype(created)::value_type) +
                3 * sizeof(void*) + it->first.capacity() + 1 + (it->second ? sizeof(Obj) : 0);
            delete it->second;
            it = created.erase(it);
        }
    }
    void Clear() { for (auto& kv : created) delete kv.second; created.clear(); estimatedCreatedBytes = 0; }
    ~OldCtx() { Clear(); }
    void AddCreator(std::string const& k, std::function<Obj*(PlayerbotAI*)> f) { creators[k] = std::move(f); }
    std::set<std::string> Keys() { std::set<std::string> s; for (auto& kv : created) s.insert(kv.first); return s; }
    Obj* At(std::string const& key) { auto it = created.find(key); return it == created.end() ? nullptr : it->second; }
    std::map<std::string, Obj*> created;
    std::recursive_mutex createdMutex;
    size_t estimatedCreatedBytes = 0;
};

// ----------------------------------------------- (3) old vs new, randomized
static void TestAgainstOld()
{
    std::vector<std::string> const kinds = { "spell id", "health", "friendly unit without aura", "item for spell",
        "inventory items", "x", "a very long value name beyond sso" };
    NewCtx nw; OldCtx od;
    RegisterCreators(nw, kinds); RegisterCreators(od, kinds);
    std::mt19937 rng(42);
    std::vector<std::string> pool;
    for (auto const& k : kinds)
    {
        pool.push_back(k);
        for (int q = 0; q < 6; ++q)
            pool.push_back(ai::value_key::Qualified(k, RandomText(rng)));
        pool.push_back(ai::value_key::Qualified(k, int32(rng())));
    }
    for (int q = 0; q < 10; ++q)
        pool.push_back(ai::value_key::Qualified("unknown name", RandomText(rng))); // no creator: never stored
    pool.push_back("");

    for (int step = 0; step < 200000; ++step)
    {
        std::string const& key = pool[rng() % pool.size()];
        unsigned const op = rng() % 100;
        if (op < 85)
        {
            int const callsBefore = g_creatorCalls;
            Obj* const a = nw.Create(key, nullptr);
            int const callsNew = g_creatorCalls - callsBefore;
            Obj* const b = od.Create(key, nullptr);
            int const callsOld = g_creatorCalls - callsBefore - callsNew;
            CHECK((a == nullptr) == (b == nullptr));
            CHECK(callsNew == callsOld);
            if (a && b)
            {
                CHECK(a->kind == b->kind);
                CHECK(a->GetQualifier() == b->GetQualifier());
                CHECK(nw.At(key) == a);            // stored under exactly this key
                CHECK(nw.Create(key, nullptr) == a); // reuse: same object, no creation
            }
        }
        else if (op < 93)
        {
            nw.Erase(key); od.Erase(key);
            CHECK(nw.At(key) == nullptr);
        }
        else if (op < 99)
        {
            char const first = char('a' + rng() % 26);
            auto pred = [first](const std::string& n, Obj*) { return !n.empty() && n[0] == first; };
            size_t const before = od.created.size();
            od.EraseIf(pred);
            CHECK(nw.EraseIf(pred) == before - od.created.size());
        }
        else
        {
            nw.Clear(); od.Clear();
        }
        if (step % 97 == 0)
        {
            CHECK(nw.Keys() == od.Keys());
            CHECK(nw.GetEstimatedCreatedBytes() == od.estimatedCreatedBytes);
            CHECK(nw.GetCreatedCount() == od.created.size());
        }
    }
    CHECK(nw.Keys() == od.Keys());
    CHECK(nw.GetEstimatedCreatedBytes() == od.estimatedCreatedBytes);
    for (auto const& k : pool)
        if (k.compare(0, 12, "unknown name") == 0 || k.empty())
            CHECK(!nw.IsCreated(k));                 // unsupported names are not retained
}

// ---------------------------------------- (4) lifecycle and context order
struct ListCtx : public NewCtx {};

static void TestLifecycle()
{
    NewCtx ctx;
    RegisterCreators(ctx, { "spell id", "health" });
    std::string const key = ai::value_key::Qualified("spell id", "fireball");

    CHECK(!ctx.IsCreated(key));
    Obj* const first = ctx.Create(key, nullptr);                           // lazy creation
    CHECK(first && first->GetQualifier() == "fireball" && ctx.IsCreated(key));
    CHECK(ctx.Create(key, nullptr) == first);                              // reuse
    CHECK(ctx.Create(std::string(key), nullptr) == first);                 // temporary key
    CHECK(ctx.Create(ai::value_key::Qualified(std::string_view("spell id"), std::string_view("fireball")), nullptr) == first);

    // Only serials are kept across a removal: the removed object is deleted
    // and must never be touched again (the lookup holds no pointer cache).
    int const firstSerial = first->serial;
    ctx.Erase(key);                                                        // Erase -> fresh object
    CHECK(!ctx.IsCreated(key));
    Obj* const second = ctx.Create(key, nullptr);
    CHECK(second && second->serial != firstSerial && second->GetQualifier() == "fireball");
    int const secondSerial = second->serial;

    CHECK(ctx.EraseIf([&](const std::string& n, Obj*) { return n == key; }) == 1u); // EraseIf (ClearExpiredValues path)
    Obj* const third = ctx.Create(key, nullptr);
    CHECK(third && third->serial != secondSerial);
    int const thirdSerial = third->serial;

    ctx.Clear();                                                           // Clear (ClearValues / destructor path)
    CHECK(ctx.GetCreatedCount() == 0u && ctx.GetEstimatedCreatedBytes() == 0u);
    Obj* const fourth = ctx.Create(key, nullptr);
    CHECK(fourth && fourth->serial != thirdSerial && fourth->GetQualifier() == "fireball");

    CHECK(ctx.Create("no such value", nullptr) == nullptr);
    CHECK(!ctx.IsCreated("no such value"));
    CHECK(ctx.Create("", nullptr) == nullptr);

    // NamedObjectContextList: the first context that answers wins (AddFront
    // contexts first), later ones are not asked once an object exists.
    ai::NamedObjectContextList<Obj> list;
    auto* base = new ListCtx(); RegisterCreators(*base, { "health", "spell id" });
    auto* front = new ListCtx(); RegisterCreators(*front, { "health" });
    list.Add(base); list.AddFront(front);
    Obj* const h = list.GetObject("health", nullptr);
    CHECK(h && front->IsCreated("health") && !base->IsCreated("health"));
    CHECK(list.GetObject("health", nullptr) == h);
    Obj* const s = list.GetObject(key, nullptr);
    CHECK(s && base->IsCreated(key) && !front->IsCreated(key));
    CHECK(list.GetObject("nothing", nullptr) == nullptr && !front->IsCreated("nothing") && !base->IsCreated("nothing"));
}

// --------------------------------------- (5) re-entrancy and concurrency
struct ReentrantCtx : public NewCtx {};

static void TestReentrancyAndThreads()
{
    ReentrantCtx ctx;
    RegisterCreators(ctx, { "inner" });
    Obj* innerSeen = nullptr;
    ctx.AddCreator("outer", [&](PlayerbotAI*) {
        // A value constructor that looks up another value of the same context
        // while Create holds the (recursive) lock.
        innerSeen = ctx.Create(ai::value_key::Qualified("inner", int32(7)), nullptr);
        return new Obj(++g_serial, "outer");
    });
    Obj* const outer = ctx.Create("outer", nullptr);
    CHECK(outer && innerSeen && innerSeen->GetQualifier() == "7");
    CHECK(ctx.Create("inner::7", nullptr) == innerSeen);
    CHECK(ctx.Create("outer", nullptr) == outer);

    NewCtx shared;
    RegisterCreators(shared, { "spell id" });
    std::vector<std::string> keys;
    for (int i = 0; i < 64; ++i)
        keys.push_back(ai::value_key::Qualified("spell id", int32(i)));
    std::vector<std::vector<Obj*>> seen(4, std::vector<Obj*>(keys.size(), nullptr));
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            for (int r = 0; r < 2000; ++r)
                for (size_t i = 0; i < keys.size(); ++i)
                {
                    Obj* const o = shared.Create(keys[(i + t * 7) % keys.size()], nullptr);
                    Obj*& slot = seen[t][(i + t * 7) % keys.size()];
                    if (!slot) slot = o;
                    else if (slot != o) slot = reinterpret_cast<Obj*>(1); // must never change
                }
        });
    for (auto& th : threads) th.join();
    for (size_t i = 0; i < keys.size(); ++i)
        for (int t = 1; t < 4; ++t)
            CHECK(seen[t][i] == seen[0][i] && seen[0][i] != reinterpret_cast<Obj*>(1));
    CHECK(shared.GetCreatedCount() == keys.size());
}

int main()
{
    TestKeys();
    TestOverloads();
    TestAgainstOld();
    TestLifecycle();
    TestReentrancyAndThreads();
    std::printf("%s (%d checks, %d failed)\n", g_fail ? "FAILED" : "ALL PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
