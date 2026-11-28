// QUEST_START_ITEM_KEEP_20261121
// Miniature of the core rules UseQuestGiverItem now relies on.
// Player::AddQuest keeps the giver slot when the item is a required objective
// or the quest source item, and destroys that slot only when it is neither.
// GiveQuestSourceItemIfNeed adds a source copy only while held < SrcItemCount
// and, when max_count is set, held < max_count.
// TakeOrReplaceQuestStartItems leaves the item in place when the source item
// is also the item that starts this quest, so abandoning does not recreate it.
// g++ -std=c++17 tests/QuestStartItemKeepTest.cpp
#include <cstdint>
#include <cstdio>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

namespace
{
    constexpr int kReqSlots = 4;

    struct AcceptResult
    {
        bool giverKept = false;
        std::uint32_t sourceCopiesAdded = 0;
        std::uint32_t heldAfter = 0;
    };

    // Player::AddQuest, the TYPEMASK_ITEM branch, then GiveQuestSourceItemIfNeed.
    // heldSrc is the count of the source item before accept, including the giver
    // when the giver is that item. maxCount 0 means the item template has no cap.
    AcceptResult AcceptStartItem(std::uint32_t giverId, std::uint32_t srcId, std::uint32_t srcCount,
        std::uint32_t maxCount, std::uint32_t heldSrc, std::uint32_t const req[kReqSlots])
    {
        AcceptResult out;
        bool keep = srcId != 0 && giverId == srcId;
        for (int i = 0; i < kReqSlots && !keep; ++i)
            keep = req[i] != 0 && req[i] == giverId;
        out.giverKept = keep;

        // A source-item giver is always kept, so the held count does not drop.
        std::uint32_t held = heldSrc;
        if (srcId != 0 && srcCount > held)
        {
            std::uint32_t need = srcCount - held;
            if (maxCount == 0 || held < maxCount)
            {
                std::uint32_t room = maxCount == 0 ? need : maxCount - held;
                out.sourceCopiesAdded = need < room ? need : room;
                held += out.sourceCopiesAdded;
            }
        }
        out.heldAfter = held;
        return out;
    }

    // TakeOrReplaceQuestStartItems: giveQuestStartItem && quest_id == item->StartQuest
    // returns without creating a replacement.
    bool AbandonRecreatesSourceItem(std::uint32_t questId, std::uint32_t sourceItemStartQuest)
    {
        if (questId == sourceItemStartQuest)
            return false;
        return true;
    }
}

int main()
{
    std::uint32_t none[kReqSlots] = {0, 0, 0, 0};

    // Source and required, one already held, max_count 1. Keep it. No second copy.
    {
        std::uint32_t req[kReqSlots] = {10, 0, 0, 0};
        AcceptResult r = AcceptStartItem(10, 10, 1, 1, 1, req);
        CHECK(r.giverKept);
        CHECK(r.sourceCopiesAdded == 0);
        CHECK(r.heldAfter == 1);
    }

    // Source item only (the giver is not a deliver objective). Still kept.
    {
        AcceptResult r = AcceptStartItem(10, 10, 1, 1, 1, none);
        CHECK(r.giverKept);
        CHECK(r.sourceCopiesAdded == 0);
        CHECK(r.heldAfter == 1);
    }

    // Required in a later objective slot, not the source item. Kept, and the
    // separate source item is still supplied once.
    {
        std::uint32_t req[kReqSlots] = {0, 0, 10, 0};
        AcceptResult r = AcceptStartItem(10, 40, 1, 1, 0, req);
        CHECK(r.giverKept);
        CHECK(r.sourceCopiesAdded == 1);
        CHECK(r.heldAfter == 1);
    }

    // Starter is neither source nor objective. The slot goes away. The real
    // source item is given because none is held yet.
    {
        AcceptResult r = AcceptStartItem(10, 40, 1, 1, 0, none);
        CHECK(!r.giverKept);
        CHECK(r.sourceCopiesAdded == 1);
        CHECK(r.heldAfter == 1);
    }

    // Same shape, but the source item is already at its cap. No second copy.
    {
        AcceptResult r = AcceptStartItem(10, 40, 2, 1, 1, none);
        CHECK(!r.giverKept);
        CHECK(r.sourceCopiesAdded == 0);
        CHECK(r.heldAfter == 1);
    }

    // No source item on the quest. A starter that is not required is removed
    // and nothing is created in its place.
    {
        AcceptResult r = AcceptStartItem(10, 0, 0, 1, 0, none);
        CHECK(!r.giverKept);
        CHECK(r.sourceCopiesAdded == 0);
        CHECK(r.heldAfter == 0);
    }

    // max_count 0 is unlimited. Held 1, source count 3, so two copies are added.
    {
        AcceptResult r = AcceptStartItem(10, 40, 3, 0, 1, none);
        CHECK(!r.giverKept);
        CHECK(r.sourceCopiesAdded == 2);
        CHECK(r.heldAfter == 3);
    }

    // The source item is the item that starts this quest. Abandon leaves it;
    // it does not create a new copy. A source item that starts some other
    // quest is not protected by that early return.
    CHECK(!AbandonRecreatesSourceItem(20, 20));
    CHECK(AbandonRecreatesSourceItem(20, 0));
    CHECK(AbandonRecreatesSourceItem(20, 21));

    if (failures)
    {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("all passed\n");
    return 0;
}
