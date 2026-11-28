#pragma once

// FAKE_COMBAT_FIX_20261101: a bot whose combat engine is held only by its own
// (or a group member's) unreachable target, while the core reports no combat,
// stood still for hours (Daewea/Astayell 2026-11-01): "has attackers" counted
// the target, ChaseTo fell back to MoveChase and returned true without moving,
// and the travel triggers (non-combat engine only) never ran.
//
// Applies to bots without a real player master. State is owned by the bot's
// AI, with ignore slots in its "manual int"/"manual time" values.
// Include after playerbot/playerbot.h.

#include "Group/Group.h"
#include <cmath>
#include <ctime>
#include <string>

namespace ai
{
namespace fake_combat_fix
{
    // Unit ignored as a fake-combat target for this long (seconds).
    constexpr time_t IGNORE_SECONDS = 120;
    // LOW_ACTIVITY_FIX_20261104: the same unit marked unreachable again within
    // REPEAT_WINDOW_SECONDS after its ignore ran out is ignored this long.
    constexpr time_t REPEAT_IGNORE_SECONDS = 600;
    constexpr time_t REPEAT_WINDOW_SECONDS = 600;

    // LOW_ACTIVITY_FIX_20261104: until is the stored ignore end of this unit
    // (0 = none). A repeat is a unit re-picked after its ignore ran out.
    inline time_t IgnoreSecondsFor(time_t now, time_t until)
    {
        bool const repeat = until > 0 && until <= now && now - until <= REPEAT_WINDOW_SECONDS;
        return repeat ? REPEAT_IGNORE_SECONDS : IGNORE_SECONDS;
    }
    constexpr int IGNORE_SLOTS = 4;
    // ChaseTo: no progress for this long before the path is checked.
    constexpr time_t CHASE_STALL_SECONDS = 10;
    constexpr float CHASE_PROGRESS_YARDS = 1.0f;
    constexpr float CHASE_TARGET_MOVED_YARDS = 5.0f;
    // Combat engine without a real fight: no displacement for this long.
    constexpr time_t COMBAT_STALL_SECONDS = 20;
    constexpr float COMBAT_STALL_RADIUS = 3.0f;

    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_FAKE_COMBAT: every bot without a real
    // player master (was organic TESTBOTs only); real players and bots a real
    // player commands stay excluded.
    inline bool Applies(PlayerbotAI* ai, Player* bot)
    {
        return ai && bot && bot->GetSession() && !ai->IsRealPlayer() && !ai->HasRealPlayerMaster();
    }

    inline Value<int32>* Int(PlayerbotAI* ai, std::string const& key)
    {
        return ai->GetAiObjectContext()->GetValue<int32>("manual int", key);
    }

    inline Value<time_t>* Time(PlayerbotAI* ai, std::string const& key)
    {
        return ai->GetAiObjectContext()->GetValue<time_t>("manual time", key);
    }

    // Full ObjectGuid (raw uint64) in two "manual int" halves: a counter alone
    // is not unique across high guid types.
    inline ObjectGuid GetGuid(PlayerbotAI* ai, std::string const& key)
    {
        uint64 const lo = uint32(Int(ai, key + " lo")->Get());
        uint64 const hi = uint32(Int(ai, key + " hi")->Get());
        return ObjectGuid((hi << 32) | lo);
    }

    inline void SetGuid(PlayerbotAI* ai, std::string const& key, ObjectGuid const& guid)
    {
        uint64 const raw = guid.GetRawValue();
        Int(ai, key + " lo")->Set(int32(uint32(raw & 0xFFFFFFFFull)));
        Int(ai, key + " hi")->Set(int32(uint32(raw >> 32)));
    }

    // A unit that really fights the bot, its pet or a group member: never ignored.
    inline bool IsRealThreat(Unit* unit, Player* bot)
    {
        if (!unit || !bot)
            return false;

        if (bot->getAttackers().count(unit))
            return true;

        if (Pet* pet = bot->GetPet())
            if (pet->getAttackers().count(unit))
                return true;

        Unit* victim = unit->GetVictim();
        if (!victim)
            return false;

        Player* victimPlayer = victim->GetCharmerOrOwnerPlayerOrPlayerItself();
        if (!victimPlayer)
            return false;

        if (victimPlayer == bot)
            return true;

        Group* group = bot->GetGroup();
        return group && group->IsMember(victimPlayer->GetObjectGuid());
    }

    inline bool IsIgnored(PlayerbotAI* ai, Player* bot, Unit* unit)
    {
        if (!unit || !ai)
            return false;

        // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A2_CORRECTION: untouched bots
        // need only a field read. Overwriting/resetting a slot may leave a
        // higher bound; the slot checks remain authoritative.
        time_t const latest = ai->GetFakeCombatIgnoreUntil();
        if (!latest)
            return false;
        time_t const now = time(nullptr);
        if (latest <= now)
            return false;
        if (!Applies(ai, bot))
            return false;

        ObjectGuid const guid = unit->GetObjectGuid();
        for (int i = 0; i < IGNORE_SLOTS; ++i)
        {
            std::string const n = std::to_string(i);
            if (Time(ai, "fake combat ignore until " + n)->Get() > now &&
                GetGuid(ai, "fake combat ignore guid " + n) == guid)
                return true;
        }
        return false;
    }

    inline void ResetCombatValues(PlayerbotAI* ai)
    {
        AiObjectContext* context = ai->GetAiObjectContext();
        context->GetValue<std::list<ObjectGuid>>("attackers")->Reset();
        context->GetValue<std::list<ObjectGuid>>("attackers", 1)->Reset();
        context->GetValue<bool>("has attackers")->Reset();
    }

    // Stores the unit in a free (or the oldest) slot for IGNORE_SECONDS.
    inline void MarkIgnored(PlayerbotAI* ai, Player* bot, Unit* unit)
    {
        if (!unit || !Applies(ai, bot))
            return;

        time_t const now = time(nullptr);
        ObjectGuid const guid = unit->GetObjectGuid();
        int slot = 0;
        time_t oldest = 0;
        time_t sameUntil = 0; // LOW_ACTIVITY_FIX_20261104
        for (int i = 0; i < IGNORE_SLOTS; ++i)
        {
            std::string const n = std::to_string(i);
            time_t const until = Time(ai, "fake combat ignore until " + n)->Get();
            // LOW_ACTIVITY_FIX_20261104: also a recently expired slot of this unit.
            if (until > 0 && until + REPEAT_WINDOW_SECONDS >= now && GetGuid(ai, "fake combat ignore guid " + n) == guid)
            {
                slot = i;
                sameUntil = until;
                break;
            }
            if (i == 0 || until < oldest)
            {
                oldest = until;
                slot = i;
            }
        }

        std::string const n = std::to_string(slot);
        SetGuid(ai, "fake combat ignore guid " + n, guid);
        time_t const newUntil = now + IgnoreSecondsFor(now, sameUntil);
        Time(ai, "fake combat ignore until " + n)->Set(newUntil); // LOW_ACTIVITY_FIX_20261104
        ai->NoteFakeCombatIgnoreUntil(newUntil);

        Unit* current = ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Get();
        if (current && current->GetObjectGuid() == unit->GetObjectGuid())
            ai->GetAiObjectContext()->GetValue<Unit*>("current target")->Set(nullptr);

        ResetCombatValues(ai);
    }

    inline void ResetChase(PlayerbotAI* ai)
    {
        SetGuid(ai, "fake combat chase guid", ObjectGuid());
        Time(ai, "fake combat chase since")->Set(0);
    }

    // Progress of the current chase. Progress: the distance to the target
    // dropped by CHASE_PROGRESS_YARDS, or the target itself moved
    // CHASE_TARGET_MOVED_YARDS (a moving target is a normal delay). Returns
    // true once a chase on the same target made no progress for
    // CHASE_STALL_SECONDS.
    inline bool NoteChase(PlayerbotAI* ai, Player* bot, WorldObject* target, float distance)
    {
        if (!target || !Applies(ai, bot))
            return false;

        time_t const now = time(nullptr);
        ObjectGuid const guid = target->GetObjectGuid();
        int32 const dist10 = int32(distance * 10.0f);
        int32 const tx10 = int32(target->GetPositionX() * 10.0f);
        int32 const ty10 = int32(target->GetPositionY() * 10.0f);

        Value<time_t>* sinceValue = Time(ai, "fake combat chase since");
        Value<int32>* bestValue = Int(ai, "fake combat chase best");
        Value<int32>* txValue = Int(ai, "fake combat chase tx");
        Value<int32>* tyValue = Int(ai, "fake combat chase ty");

        float const targetMoved = std::hypot(float(tx10 - txValue->Get()) / 10.0f, float(ty10 - tyValue->Get()) / 10.0f);
        bool const restart = GetGuid(ai, "fake combat chase guid") != guid || !sinceValue->Get() || now - sinceValue->Get() > 60 ||
            targetMoved > CHASE_TARGET_MOVED_YARDS ||
            dist10 < bestValue->Get() - int32(CHASE_PROGRESS_YARDS * 10.0f);
        if (restart)
        {
            SetGuid(ai, "fake combat chase guid", guid);
            sinceValue->Set(now);
            bestValue->Set(dist10);
            txValue->Set(tx10);
            tyValue->Set(ty10);
            return false;
        }

        return now - sinceValue->Get() >= CHASE_STALL_SECONDS;
    }

    // Combat engine, core not in combat and no real threat among the
    // attackers: true once the bot did not leave a COMBAT_STALL_RADIUS circle
    // for COMBAT_STALL_SECONDS of this combat-engine episode.
    inline bool CombatStalled(PlayerbotAI* ai, Player* bot)
    {
        time_t const now = time(nullptr);
        time_t const combatStart = ai->GetAiObjectContext()->GetValue<time_t>("combat start time")->Get();
        int32 const x10 = int32(bot->GetPositionX() * 10.0f);
        int32 const y10 = int32(bot->GetPositionY() * 10.0f);

        Value<time_t>* sinceValue = Time(ai, "fake combat anchor since");
        Value<int32>* xValue = Int(ai, "fake combat anchor x");
        Value<int32>* yValue = Int(ai, "fake combat anchor y");

        float const moved = std::hypot(float(x10 - xValue->Get()) / 10.0f, float(y10 - yValue->Get()) / 10.0f);
        if (!sinceValue->Get() || sinceValue->Get() < combatStart || now - sinceValue->Get() > 2 * COMBAT_STALL_SECONDS + 10 ||
            moved > COMBAT_STALL_RADIUS)
        {
            sinceValue->Set(now);
            xValue->Set(x10);
            yValue->Set(y10);
            return false;
        }

        return now - sinceValue->Get() >= COMBAT_STALL_SECONDS;
    }

    inline void ResetCombatStall(PlayerbotAI* ai)
    {
        Time(ai, "fake combat anchor since")->Set(0);
    }
}
}
