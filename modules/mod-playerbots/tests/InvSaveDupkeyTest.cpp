// Unit test for INV_SAVE_DUPKEY_20261026.
// Build/run (module root): g++ -std=c++17 tests/InvSaveDupkeyTest.cpp -o /tmp/isd && /tmp/isd
//
// Self-contained model of the core item-state machine. It mirrors:
//   Item::SetState / AddToUpdateQueueOf / RemoveFromUpdateQueueOf  (src/game/Objects/Item.cpp:816-900)
//   Item::SaveToDB NEW=REPLACE, CHANGED=UPDATE, REMOVED=DELETE    (Item.cpp:330-483)
//   Player::MoveItemFromInventory                                  (Player.cpp:12822)
//   Player::MoveItemToInventory(dest, item, update, inDB)          (Player.cpp:12838-12856, Player.h:1397)
//   Player::_StoreItem empty slot -> CHANGED, merge -> source REMOVED (Player.cpp:12466-12575)
//   Player::_SaveInventory NEW=INSERT, CHANGED=UPDATE guid, REMOVED=DELETE (Player.cpp:18879-18994)
//   SqlTransaction::Execute: first failing stmt -> rollback + abort (shared/Database/SqlOperations.cpp:56-77)
//   character_inventory = MyISAM (no rollback), item_instance = InnoDB (rollback).
// The playerbot give path (GiveItemAction.cpp:40-42 / GuildShareItemAction.cpp:52-54) is
//   MoveItemFromInventory(giver) ; SetOwnerGuid(receiver) ; receiver.MoveItemToInventory(dest,item,true,inDB)
// and is run with inDB=false (old) and inDB=true (fix).
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include <memory>

static int g_fail = 0;
static void expect(bool c, const std::string& n) { std::printf("%s %s\n", c ? "PASS" : "FAIL", n.c_str()); if (!c) ++g_fail; }

enum State { NEW, CHANGED, UNCHANGED, REMOVED };
static const char* SN[] = {"NEW", "CHANGED", "UNCHANGED", "REMOVED"};

struct Player;
struct Item {
    unsigned guid; unsigned entry; unsigned count; unsigned owner = 0; State st = NEW; int qpos = -1; int slot = -1;
    bool deleted = false;
    void SetState(State s, Player* p);
    void AddToQueue(Player* p);
    void RemoveFromQueue(Player* p);
};

struct CiRow { unsigned guid; int slot; unsigned tmpl; };
struct IiRow { unsigned owner; unsigned count; };
struct DB {
    std::map<unsigned, CiRow> ci;        // MyISAM, PK item
    std::map<unsigned, IiRow> ii;        // InnoDB, PK guid
    int dupErrors = 0;
};

struct Op { enum K { CI_INS, CI_UPD, CI_DEL, II_REP, II_UPD, II_DEL } k; unsigned item, owner, count; int slot; unsigned tmpl; };

struct Player {
    unsigned guid; std::map<int, Item*> slots; std::vector<Item*> queue;
    explicit Player(unsigned g) : guid(g) {}
    Item* At(int s) { auto it = slots.find(s); return it == slots.end() ? nullptr : it->second; }
    void MoveItemFromInventory(Item* it) { slots.erase(it->slot); it->slot = -1; it->RemoveFromQueue(this); }
    // _StoreItem single destination
    Item* StoreItem(int slot, Item* it) {
        Item* dst = At(slot);
        if (!dst) { slots[slot] = it; it->slot = slot; it->owner = guid; it->SetState(CHANGED, this); return it; }
        dst->count += it->count;
        it->owner = guid;                       // Player.cpp:12569
        it->SetState(REMOVED, this);            // NEW+REMOVED -> "delete this"
        dst->SetState(CHANGED, this);
        return dst;
    }
    Item* MoveItemToInventory(int slot, Item* it, bool inDB) {
        Item* last = StoreItem(slot, it);
        if (last == it) { if (last->owner != guid) last->owner = guid; last->SetState(inDB ? CHANGED : NEW, this); }
        return last;
    }
    // _SaveInventory + Item::SaveToDB, collected as one transaction
    std::vector<Op> Save() {
        std::vector<Op> ops;
        for (Item* it : queue) {
            if (!it) continue;
            switch (it->st) {
                case NEW:     ops.push_back({Op::CI_INS, it->guid, guid, it->count, it->slot, it->entry}); break;
                case CHANGED: ops.push_back({Op::CI_UPD, it->guid, guid, it->count, it->slot, it->entry}); break;
                case REMOVED: ops.push_back({Op::CI_DEL, it->guid, guid, 0, -1, 0}); break;
                default: break;
            }
            switch (it->st) {
                case NEW:     ops.push_back({Op::II_REP, it->guid, it->owner, it->count, 0, 0}); break;
                case CHANGED: ops.push_back({Op::II_UPD, it->guid, it->owner, it->count, 0, 0}); break;
                case REMOVED: ops.push_back({Op::II_DEL, it->guid, 0, 0, 0, 0}); it->deleted = true; break;
                default: break;
            }
            if (it->st != REMOVED) { it->qpos = -1; it->st = UNCHANGED; }
        }
        queue.clear();
        return ops;
    }
};

void Item::SetState(State s, Player* p) {
    if (st == NEW && s == REMOVED) { RemoveFromQueue(p); deleted = true; return; } // "delete this"
    if (s != UNCHANGED) { if (st != NEW) st = s; AddToQueue(p); }
    else { qpos = -1; st = UNCHANGED; }
}
void Item::AddToQueue(Player* p) {
    if (qpos >= 0) return;
    if (p->guid != owner) return;            // owner mismatch -> refused (Item.cpp:859)
    p->queue.push_back(this); qpos = int(p->queue.size()) - 1;
}
void Item::RemoveFromQueue(Player* p) {
    if (qpos < 0) return;
    if (p->guid != owner) return;            // Item.cpp:889
    p->queue[qpos] = nullptr; qpos = -1;
}

// Execute one player's save transaction against the DB with MyISAM/InnoDB semantics.
static bool Commit(DB& db, const std::vector<Op>& ops) {
    std::map<unsigned, IiRow> iiBackup = db.ii;
    for (const Op& o : ops) {
        switch (o.k) {
            case Op::CI_INS:
                if (db.ci.count(o.item)) { db.dupErrors++; db.ii = iiBackup; return false; } // rollback InnoDB only
                db.ci[o.item] = {o.owner, o.slot, o.tmpl}; break;
            case Op::CI_UPD: { auto it = db.ci.find(o.item); if (it != db.ci.end()) it->second = {o.owner, o.slot, o.tmpl}; } break;
            case Op::CI_DEL: db.ci.erase(o.item); break;
            case Op::II_REP: db.ii[o.item] = {o.owner, o.count}; break;
            case Op::II_UPD: { auto it = db.ii.find(o.item); if (it != db.ii.end()) it->second = {o.owner, o.count}; } break;
            case Op::II_DEL: db.ii.erase(o.item); break;
        }
    }
    return true;
}

static const unsigned MAGE = 40158, RECV = 40159, ENTRY = 5349;

// Persist an item for the mage (conjured, then saved -> UNCHANGED, rows in both tables).
static Item* PersistedAtMage(Player& mage, DB& db, unsigned guid, int slot, unsigned count = 20) {
    Item* it = new Item{guid, ENTRY, count}; it->owner = MAGE;
    mage.StoreItem(slot, it);
    Commit(db, mage.Save());
    return it;
}

static void GivePath(Player& giver, Player& recv, Item* it, int dstSlot, bool inDB) {
    giver.MoveItemFromInventory(it);         // GiveItemAction.cpp:40
    it->owner = recv.guid;                   // :41 SetOwnerGuid
    recv.MoveItemToInventory(dstSlot, it, inDB); // :42
}

static void CaseA(bool inDB) {
    std::string p = std::string(inDB ? "fix" : "old") + " (a) persisted UNCHANGED: ";
    DB db; Player mage(MAGE), recv(RECV);
    Item* it = PersistedAtMage(mage, db, 1001, 23);
    expect(it->st == UNCHANGED && db.ci.count(1001) && db.ci[1001].guid == MAGE && db.ii[1001].owner == MAGE, p + "precondition rows at mage, UNCHANGED");
    GivePath(mage, recv, it, 30, inDB);
    expect(it->st == (inDB ? CHANGED : NEW), p + "state after move = " + SN[it->st]);
    expect(it->qpos >= 0 && recv.queue.size() == 1, p + "queued at receiver");
    expect(mage.queue.empty() || mage.queue[0] == nullptr, p + "not queued at mage");
    bool ok = Commit(db, recv.Save());
    if (inDB) {
        expect(ok && db.dupErrors == 0, p + "receiver save: no Duplicate entry");
        expect(db.ci[1001].guid == RECV && db.ci[1001].slot == 30, p + "ci row moved to receiver (UPDATE)");
        expect(db.ii[1001].owner == RECV, p + "item_instance.owner_guid = receiver");
        expect(db.ci.size() == 1, p + "exactly one ci row");
    } else {
        expect(!ok && db.dupErrors == 1, p + "OLD reproduces Duplicate entry (INSERT)");
        expect(db.ci[1001].guid == MAGE && db.ii[1001].owner == MAGE, p + "OLD: rows stay at mage (ii rolled back) = observed live");
    }
}

static void CaseB(bool inDB) {
    std::string p = std::string(inDB ? "fix" : "old") + " (b) fresh NEW unsaved: ";
    DB db; Player mage(MAGE), recv(RECV);
    Item* it = new Item{2002, ENTRY, 20}; it->owner = MAGE;
    mage.StoreItem(24, it);                   // conjured, not yet saved
    expect(it->st == NEW && it->qpos >= 0, p + "precondition NEW, queued at mage");
    GivePath(mage, recv, it, 31, inDB);
    expect(it->st == NEW, p + "stays NEW (Item.cpp:830)");
    expect(mage.queue[0] == nullptr, p + "removed from mage queue");
    bool okR = Commit(db, recv.Save());
    bool okM = Commit(db, mage.Save());
    expect(okR && okM && db.dupErrors == 0, p + "no Duplicate entry");
    expect(db.ci.count(2002) && db.ci[2002].guid == RECV && db.ii[2002].owner == RECV, p + "inserted once at receiver");
    expect(db.ci.size() == 1 && db.ii.size() == 1, p + "no stale row at mage");
}

static void CaseC(bool inDB) {
    std::string p = std::string(inDB ? "fix" : "old") + " (c) merge into receiver stack: ";
    // c1: persisted source
    {
        DB db; Player mage(MAGE), recv(RECV);
        Item* src = PersistedAtMage(mage, db, 3001, 23, 20);
        Item* dst = new Item{3002, ENTRY, 5}; dst->owner = RECV; recv.StoreItem(30, dst); Commit(db, recv.Save());
        GivePath(mage, recv, src, 30, inDB);
        expect(src->st == REMOVED && !src->deleted, p + "persisted source -> REMOVED (queued for DELETE)");
        expect(dst->st == CHANGED && dst->count == 25, p + "target stack CHANGED, count 25");
        bool ok = Commit(db, recv.Save());
        expect(ok && db.dupErrors == 0, p + "no Duplicate entry");
        expect(!db.ci.count(3001) && !db.ii.count(3001), p + "mage row + instance of source deleted");
        expect(db.ci[3002].guid == RECV && db.ii[3002].count == 25, p + "receiver stack saved with 25");
    }
    // c2: fresh NEW source -> deleted in memory, never written
    {
        DB db; Player mage(MAGE), recv(RECV);
        Item* src = new Item{3003, ENTRY, 20}; src->owner = MAGE; mage.StoreItem(23, src);
        Item* dst = new Item{3004, ENTRY, 5}; dst->owner = RECV; recv.StoreItem(30, dst); Commit(db, recv.Save());
        GivePath(mage, recv, src, 30, inDB);
        expect(src->deleted, p + "fresh source deleted (NEW+REMOVED) - caller must not touch it afterwards");
        Commit(db, recv.Save()); Commit(db, mage.Save());
        expect(db.dupErrors == 0 && !db.ci.count(3003) && !db.ii.count(3003), p + "fresh source never written");
        expect(db.ii[3004].count == 25, p + "receiver stack 25");
    }
}

static void CaseD(bool inDB) {
    std::string p = std::string(inDB ? "fix" : "old") + " (d) already CHANGED at mage: ";
    DB db; Player mage(MAGE), recv(RECV);
    Item* it = PersistedAtMage(mage, db, 4001, 23, 20);
    it->count = 18; it->SetState(CHANGED, &mage); // e.g. mage ate 2
    expect(it->st == CHANGED && it->qpos >= 0 && mage.queue.size() == 1, p + "precondition CHANGED in mage queue");
    GivePath(mage, recv, it, 32, inDB);
    expect(mage.queue[0] == nullptr, p + "removed from mage queue (owner still mage at removal)");
    expect(it->st == (inDB ? CHANGED : NEW) && recv.queue.size() == 1, p + "queued at receiver as " + SN[it->st]);
    bool okM = Commit(db, mage.Save());
    bool okR = Commit(db, recv.Save());
    if (inDB) {
        expect(okM && okR && db.dupErrors == 0, p + "no Duplicate entry");
        expect(db.ci[4001].guid == RECV && db.ii[4001].owner == RECV && db.ii[4001].count == 18, p + "receiver owns row, count 18");
    } else {
        expect(!okR && db.dupErrors == 1, p + "OLD reproduces Duplicate entry");
    }
}

static void CaseE(bool inDB) {
    for (int order = 0; order < 2; ++order) {
        std::string p = std::string(inDB ? "fix" : "old") + " (e) save order " + (order ? "receiver-then-mage" : "mage-then-receiver") + ": ";
        DB db; Player mage(MAGE), recv(RECV);
        Item* it = PersistedAtMage(mage, db, 5001, 23, 20);
        Item* other = new Item{5002, 7074, 1}; other->owner = RECV; recv.StoreItem(33, other); // fresh loot at receiver, same save
        GivePath(mage, recv, it, 30, inDB);
        bool ok1, ok2;
        if (order == 0) { ok1 = Commit(db, mage.Save()); ok2 = Commit(db, recv.Save()); }
        else            { ok2 = Commit(db, recv.Save()); ok1 = Commit(db, mage.Save()); }
        // second round of saves: nothing pending
        Commit(db, mage.Save()); Commit(db, recv.Save());
        if (inDB) {
            expect(ok1 && ok2 && db.dupErrors == 0, p + "no Duplicate entry");
            int atMage = 0, atRecv = 0; for (auto& r : db.ci) { if (r.second.guid == MAGE) atMage++; if (r.second.guid == RECV) atRecv++; }
            expect(atMage == 0 && db.ci[5001].guid == RECV && db.ii[5001].owner == RECV, p + "row ends at receiver only");
            expect(db.ci.count(5002) && db.ii.count(5002), p + "receiver's other loot saved (no collateral loss)");
        } else {
            expect(db.dupErrors == 1 && db.ci[5001].guid == MAGE, p + "OLD: duplicate, row stays at mage");
            bool orphan = db.ci.count(5002) && !db.ii.count(5002);
            bool lost = !db.ci.count(5002);
            expect(orphan || lost, p + "OLD: receiver loot orphaned/lost by rollback (= 180 orphan ci rows live)");
        }
    }
}

int main() {
    for (bool inDB : {false, true}) { CaseA(inDB); CaseB(inDB); CaseC(inDB); CaseD(inDB); CaseE(inDB); }
    std::printf("%s (%d failures)\n", g_fail ? "FAILED" : "ALL OK", g_fail);
    return g_fail ? 1 : 0;
}
