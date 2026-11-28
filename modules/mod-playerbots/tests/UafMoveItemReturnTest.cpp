// Unit test for UAF_MOVEITEM_RETURN_20261026.
// Build/run (module root): g++ -std=c++17 tests/UafMoveItemReturnTest.cpp -o /tmp/uaf && /tmp/uaf
//
// Self-contained model of the core return-value semantics:
//   Player::MoveItemToInventory returns StoreItem(...)              (src/game/Objects/Player.cpp:12838-12856)
//   Player::StoreItem: nullptr if pItem==nullptr, else last _StoreItem result (Player.cpp:12439-12463)
//   Player::_StoreItem empty slot -> returns pItem (or its clone, nullptr if CloneItem fails)
//                      merge      -> returns existing stack pItem2; source SetState(ITEM_REMOVED),
//                                    which deletes a fresh ITEM_NEW source immediately (Item.cpp:818-824),
//                                    a persisted source is deleted later in SaveToDB   (Player.cpp:12466-12575)
//   Failed transfer: callers check CanStoreItem first and never call MoveItemToInventory
//                    (GiveItemAction.cpp:37-38 / GuildShareItemAction.cpp:44-49); item stays with the giver.
// Items live in a registry; reading a freed item is recorded as a use-after-free.
#include <cstdio>
#include <map>
#include <set>
#include <string>

static int g_fail = 0;
static void expect(bool c, const std::string& n) { std::printf("%s %s\n", c ? "PASS" : "FAIL", n.c_str()); if (!c) ++g_fail; }

enum State { NEW, CHANGED, UNCHANGED, REMOVED };
struct Item { unsigned id; unsigned entry; unsigned count; unsigned owner; State st; };

static std::map<unsigned, Item> g_live;      // allocated items
static std::set<unsigned> g_freed;           // deleted items
static int g_uaf = 0;
static unsigned g_nextId = 1;

static unsigned NewItem(unsigned entry, unsigned count, unsigned owner, State st) { unsigned id = g_nextId++; g_live[id] = {id, entry, count, owner, st}; return id; }
static void Free(unsigned id) { g_live.erase(id); g_freed.insert(id); }
// Every dereference goes through here (models item->GetCount()/GetProto()/formatItem(item)).
static Item* Deref(unsigned id) { if (g_freed.count(id)) { ++g_uaf; return nullptr; } auto it = g_live.find(id); return it == g_live.end() ? nullptr : &it->second; }
static unsigned Count(unsigned id) { Item* i = Deref(id); return i ? i->count : 0xDEAD; }
static unsigned Entry(unsigned id) { Item* i = Deref(id); return i ? i->entry : 0xDEAD; }

struct Player {
    unsigned guid; std::map<int, unsigned> slots;
    unsigned At(int s) { auto i = slots.find(s); return i == slots.end() ? 0 : i->second; }
    void MoveItemFromInventory(unsigned id) { for (auto it = slots.begin(); it != slots.end(); ++it) if (it->second == id) { slots.erase(it); break; } }
    // _StoreItem, single destination; returns 0 for nullptr.
    unsigned StoreItem(int slot, unsigned id) {
        if (!id) return 0;
        unsigned dst = At(slot);
        if (!dst) { slots[slot] = id; Deref(id)->owner = guid; if (Deref(id)->st != NEW) Deref(id)->st = CHANGED; return id; }
        Deref(dst)->count += Deref(id)->count;
        Deref(id)->owner = guid;
        if (Deref(id)->st == NEW) Free(id); else Deref(id)->st = REMOVED; // Item.cpp:818-824
        if (Deref(dst)->st != NEW) Deref(dst)->st = CHANGED;
        return dst;
    }
    unsigned MoveItemToInventory(int slot, unsigned id, bool inDB) {
        unsigned last = StoreItem(slot, id);
        if (last && last == id) { Item* i = Deref(id); if (i->st != NEW) i->st = inDB ? CHANGED : NEW; }
        return last;
    }
};

struct Msg { unsigned entry; unsigned count; };

// OLD GiveItemAction.cpp:40-46 : formatItem(item, item->GetCount()) after the move
static Msg OldGive(Player& giver, Player& recv, unsigned item, int slot) {
    giver.MoveItemFromInventory(item);
    Deref(item)->owner = recv.guid;
    recv.MoveItemToInventory(slot, item, true);
    return {Entry(item), Count(item)};
}
// NEW (UAF_MOVEITEM_RETURN_20261026): proto/count read before, returned pointer used after
static Msg NewGive(Player& giver, Player& recv, unsigned item, int slot) {
    unsigned givenEntry = Entry(item); unsigned givenCount = Count(item);
    giver.MoveItemFromInventory(item);
    Deref(item)->owner = recv.guid;
    unsigned stored = recv.MoveItemToInventory(slot, item, true);
    return {stored ? Entry(stored) : givenEntry, givenCount};
}
// OLD GuildShareItemAction.cpp:52-57 : formatItem(item, giveCount)
static Msg OldShare(Player& giver, Player& recv, unsigned item, int slot, unsigned giveCount) {
    giver.MoveItemFromInventory(item); Deref(item)->owner = recv.guid; recv.MoveItemToInventory(slot, item, true);
    return {Entry(item), giveCount};
}
static Msg NewShare(Player& giver, Player& recv, unsigned item, int slot, unsigned giveCount) {
    unsigned givenEntry = Entry(item);
    giver.MoveItemFromInventory(item); Deref(item)->owner = recv.guid;
    unsigned stored = recv.MoveItemToInventory(slot, item, true);
    return {stored ? Entry(stored) : givenEntry, giveCount};
}

static void Reset() { g_live.clear(); g_freed.clear(); g_uaf = 0; }
static const unsigned MAGE = 1, RECV = 2, MUFFIN = 5349;

int main() {
    for (int variant = 0; variant < 2; ++variant) {
        const bool share = variant == 1;
        const std::string w = share ? "GuildShare " : "GiveItem ";
        auto Old = [&](Player& g, Player& r, unsigned it, int s) { return share ? OldShare(g, r, it, s, 20) : OldGive(g, r, it, s); };
        auto New = [&](Player& g, Player& r, unsigned it, int s) { return share ? NewShare(g, r, it, s, 20) : NewGive(g, r, it, s); };

        // 1. normal transfer into empty slot: return == item, item alive, owner = receiver
        for (State st : {UNCHANGED, NEW}) {
            const std::string p = w + "normal (" + (st == NEW ? "NEW" : "persisted") + "): ";
            Reset(); Player g{MAGE}, r{RECV}; unsigned it = NewItem(MUFFIN, 20, MAGE, st); g.slots[23] = it;
            unsigned ret = (g.MoveItemFromInventory(it), Deref(it)->owner = RECV, r.MoveItemToInventory(30, it, true));
            expect(ret == it && g_live.count(it) && Deref(it)->owner == RECV && r.At(30) == it && !g.At(23), p + "returns item itself, owned by receiver");
            Reset(); Player g2{MAGE}, r2{RECV}; unsigned a = NewItem(MUFFIN, 20, MAGE, st); g2.slots[23] = a;
            Msg mo = Old(g2, r2, a, 30); int uOld = g_uaf;
            Reset(); Player g3{MAGE}, r3{RECV}; unsigned b = NewItem(MUFFIN, 20, MAGE, st); g3.slots[23] = b;
            Msg mn = New(g3, r3, b, 30); int uNew = g_uaf;
            expect(uOld == 0 && uNew == 0, p + "no use-after-free old or new");
            expect(mo.entry == mn.entry && mo.count == mn.count && mn.count == 20, p + "message identical (entry, count 20)");
        }
        // 2. stack merge, fresh NEW source: source freed, return = existing stack, count correct
        {
            const std::string p = w + "merge fresh NEW source: ";
            Reset(); Player g{MAGE}, r{RECV}; unsigned src = NewItem(MUFFIN, 20, MAGE, NEW); g.slots[23] = src;
            unsigned dst = NewItem(MUFFIN, 5, RECV, UNCHANGED); r.slots[30] = dst;
            Msg mo = Old(g, r, src, 30);
            expect(g_freed.count(src) == 1, p + "source deleted by merge (Item.cpp:823)");
            expect(g_uaf > 0, p + "OLD code dereferences the deleted pointer (use-after-free reproduced)");
            (void)mo;
            Reset(); Player g2{MAGE}, r2{RECV}; unsigned src2 = NewItem(MUFFIN, 20, MAGE, NEW); g2.slots[23] = src2;
            unsigned dst2 = NewItem(MUFFIN, 5, RECV, UNCHANGED); r2.slots[30] = dst2;
            unsigned givenEntry = Entry(src2), givenCount = Count(src2);
            g2.MoveItemFromInventory(src2); Deref(src2)->owner = RECV;
            unsigned ret = r2.MoveItemToInventory(30, src2, true);
            expect(ret == dst2, p + "MoveItemToInventory returns the existing stack");
            expect(Count(dst2) == 25 && Deref(dst2)->st == CHANGED, p + "stack count 5+20=25, CHANGED");
            expect(g_uaf == 0 && givenEntry == MUFFIN && givenCount == 20, p + "pre-read values valid");
            Reset(); Player g3{MAGE}, r3{RECV}; unsigned src3 = NewItem(MUFFIN, 20, MAGE, NEW); g3.slots[23] = src3;
            unsigned dst3 = NewItem(MUFFIN, 5, RECV, UNCHANGED); r3.slots[30] = dst3;
            Msg mn = New(g3, r3, src3, 30);
            expect(g_uaf == 0, p + "NEW code: no use-after-free");
            expect(mn.entry == MUFFIN && mn.count == 20, p + "NEW message: given item, given count 20 (not stack total 25)");
        }
        // 3. stack merge, persisted source: REMOVED but alive until save; old = new message
        {
            const std::string p = w + "merge persisted source: ";
            Reset(); Player g{MAGE}, r{RECV}; unsigned src = NewItem(MUFFIN, 20, MAGE, UNCHANGED); g.slots[23] = src;
            unsigned dst = NewItem(MUFFIN, 5, RECV, UNCHANGED); r.slots[30] = dst;
            Msg mo = Old(g, r, src, 30);
            expect(g_uaf == 0 && Deref(src)->st == REMOVED && Count(dst) == 25, p + "source REMOVED (deleted at save), stack 25, old no UAF");
            Reset(); Player g2{MAGE}, r2{RECV}; unsigned src2 = NewItem(MUFFIN, 20, MAGE, UNCHANGED); g2.slots[23] = src2;
            unsigned dst2 = NewItem(MUFFIN, 5, RECV, UNCHANGED); r2.slots[30] = dst2;
            Msg mn = New(g2, r2, src2, 30);
            expect(g_uaf == 0 && mn.entry == mo.entry && mn.count == mo.count, p + "new message identical to old (behaviour preserved)");
        }
        // 4. failed transfer: CanStoreItem fails -> move never called, item stays with giver
        {
            const std::string p = w + "failed transfer: ";
            Reset(); Player g{MAGE}, r{RECV}; unsigned it = NewItem(MUFFIN, 20, MAGE, UNCHANGED); g.slots[23] = it;
            bool canStore = false; // receiver bags full
            if (canStore) New(g, r, it, 30);
            expect(g.At(23) == it && Deref(it)->owner == MAGE && Deref(it)->st == UNCHANGED && r.slots.empty() && g_uaf == 0,
                   p + "item untouched at giver (owner, slot, state)");
        }
        // 5. nullptr return (StoreItem(nullptr) / failed clone) -> fallback to pre-read proto, no deref
        {
            const std::string p = w + "nullptr return: ";
            Reset(); Player r{RECV};
            unsigned ret = r.MoveItemToInventory(30, 0, true);
            unsigned givenEntry = MUFFIN; Msg m{ret ? Entry(ret) : givenEntry, 20};
            expect(ret == 0 && m.entry == MUFFIN && g_uaf == 0, p + "null-check falls back to pre-read prototype");
        }
    }
    std::printf("%s (%d failures)\n", g_fail ? "FAILED" : "ALL OK", g_fail);
    return g_fail ? 1 : 0;
}
