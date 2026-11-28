#pragma once

#include <cstdint>

// QUEST_GO_TRAVEL_20261021
// Pure decisions for quest gameobject travel. No map lookups: callers pass
// what they already know so this can be tested without the server.

namespace ai
{
namespace quest_go_travel
{
    using uint32 = std::uint32_t;
    using int32 = std::int32_t;
    using int64 = std::int64_t;

    // Drop-map entries for gameobjects are negative. ObjectGuid stores the
    // entry in 24 bits, so the signed value must be made positive before it
    // is passed in. A negative int32 converted straight to uint32 keeps the
    // high bits and GetEntry() then reads a different id.
    inline uint32 GameObjectEntryFromSigned(int32 entry)
    {
        if (entry >= 0)
            return 0;
        return uint32(-static_cast<int64>(entry));
    }

    inline uint32 GuidEntryBits(uint32 entry)
    {
        return entry & 0x00FFFFFFu;
    }

    // A quest objective item from a gameobject qualifies at any drop chance
    // above zero, whatever its item class. Quest-class items stay qualified
    // when the chance cannot be read (a nested loot reference). Creature
    // sources keep the 5% floor unless the item is quest class, so a rare
    // world drop does not become a travel destination.
    inline bool QuestItemDropQualifies(int32 entry, bool questClassItem, float chance)
    {
        if (entry < 0)
            return chance > 0.0f || questClassItem;
        return questClassItem || chance > 5.0f;
    }

    // spellCreatesItem: one of the goober spell's effects creates this item.
    // itemHasLootSource: some loot template already lists the item.
    // A spell that creates the item is enough, including quest id 0 and -1
    // (any quest). Without that spell, only the goober locked to this quest
    // is used, and only when nothing else loots the item.
    inline bool GooberGrantsQuestItem(int32 gooberQuestId, uint32 questId, bool spellCreatesItem, bool itemHasLootSource)
    {
        if (questId == 0)
            return false;
        if (gooberQuestId > 0 && uint32(gooberQuestId) != questId)
            return false;
        if (spellCreatesItem)
            return true;
        return gooberQuestId > 0 && !itemHasLootSource;
    }

    // respawnTime and now are unix seconds. A respawn in the future is down
    // even when the grid is not loaded. An unloaded grid with no respawn
    // record is treated as ready: the object spawns with the grid.
    inline bool QuestGoPointReady(bool gridLoaded, bool objectPresent, bool spawned, bool lootReady, bool respawnPending)
    {
        if (respawnPending)
            return false;
        if (!gridLoaded)
            return true;
        return objectPresent && spawned && lootReady;
    }

    inline bool RespawnPending(uint32 respawnTime, uint32 now)
    {
        return respawnTime > now;
    }

    // READY_EXPIRED_20261123: a searched quest object point is adopted only
    // when the live-map check that CheckStatus applies to a READY or TRAVEL
    // target (quest_go_down) would keep it. The search reads a cached down
    // window; adopting a point that check refuses ends READY -> EXPIRED at the
    // first status check and starts another search. Forced trips skip both.
    inline bool AdoptSearchedPoint(bool forced, bool liveReady)
    {
        return forced || liveReady;
    }

    // The carried item has a spell, this creature is still a positive
    // objective, and the spell can be cast on it right now (range, auras,
    // and the other conditions the caller already checked).
    inline bool SpellItemInsteadOfAttack(bool itemHasSpell, int32 objectiveEntry, uint32 creatureEntry, uint32 have, uint32 need, bool castOk)
    {
        return itemHasSpell && castOk && need > have && objectiveEntry > 0 && uint32(objectiveEntry) == creatureEntry;
    }

    // The self-cast item is only used when the caster is inside the range
    // that spell reports. Farther away is ordinary travel, not a use.
    inline bool ObjectUseInRange(float distance, float requiredRange)
    {
        return requiredRange > 0.f && distance <= requiredRange;
    }

    // How far from the spawn the move may aim. margin is in (0, 1) and pulls
    // the point inside the spell range. The result is never larger than the
    // radius that counts as arrived, so the bot is not sent to a point that
    // can never start work. A scale below 1 applied by the caller stays inside.
    inline float ApproachDistance(float travelRadius, float useRange, float margin)
    {
        if (!(travelRadius > 0.f))
            return 0.f;
        if (!(useRange > 0.f) || !(margin > 0.f) || !(margin < 1.f))
            return travelRadius;
        float const inside = useRange * margin;
        return inside < travelRadius ? inside : travelRadius;
    }

    // Work starts only inside the spell range when the destination has one,
    // and otherwise inside the travel radius. The approach point is closer
    // than this, so arriving there does not ask for another move.
    inline bool WithinUseRange(float distance, float useRange, float travelRadius)
    {
        float limit = travelRadius > 0.f ? travelRadius : 0.f;
        if (useRange > 0.f && (limit <= 0.f || useRange < limit))
            limit = useRange;
        return limit > 0.f && distance <= limit;
    }

    // TRAVEL_EXPIRED_ARRIVAL_20261121. A TRAVEL clock that has already run
    // out. Arrive is WithinUseRange: work starts, and the retry caps are not
    // consulted. Extend is the previous close-extend, only outside that
    // arrival limit and only while a retry remains. Farther away, or a maxed
    // retry, expires. A clock that is still running does not use this; that
    // trip arrives through WithinUseRange alone and never extends here.
    enum class ExpiredTravelStep : std::uint8_t
    {
        Arrive = 0,
        Extend = 1,
        Expire = 2
    };

    inline ExpiredTravelStep ExpiredTravelOnTimer(float distance, float useRange, float travelRadius, bool moveRetryMaxed, bool extendRetryMaxed)
    {
        if (WithinUseRange(distance, useRange, travelRadius))
            return ExpiredTravelStep::Arrive;
        if (moveRetryMaxed || extendRetryMaxed)
            return ExpiredTravelStep::Expire;
        bool const insideRadius = travelRadius > 0.f && distance <= travelRadius;
        bool const insideSpell = useRange > 0.f && distance <= useRange;
        if (insideRadius || insideSpell)
            return ExpiredTravelStep::Extend;
        return ExpiredTravelStep::Expire;
    }

    // Outside the spell or interaction range the current point stays. A new
    // spawn and a retry are for after the bot is close enough to use it, or
    // for a route that has already failed on its own.
    inline bool HoldPointWhileClosing(float distance, float useRange, float travelRadius, bool routeFailed)
    {
        return !routeFailed && !WithinUseRange(distance, useRange, travelRadius);
    }

    // One interrupted quest objective, including a counter that is still zero.
    // The same destination is not stored again. A route cooldown is not stored.
    inline bool RememberInterruptedObjective(bool questObjective, bool sameDestination, bool stillShort, bool routeBlocked)
    {
        return questObjective && !sameDestination && stillShort && !routeBlocked;
    }

    // Resume that one objective after a fight or another quest. A timed
    // delivery and a route cooldown both come first.
    inline bool ResumeInterruptedObjective(bool remembered, bool stillShort, bool timedFirst, bool routeBlocked)
    {
        return remembered && stillShort && !timedFirst && !routeBlocked;
    }

    // Remaining time covers the walk, with margin for stops. Speed is yards
    // per second. A quest that cannot be delivered in time is not planned.
    inline bool TimedDeliveryReachable(uint32 limitSeconds, float distanceYards, float yardsPerSecond, float margin)
    {
        if (limitSeconds == 0 || !(yardsPerSecond > 0.f) || !(margin > 0.f))
            return false;
        if (!(distanceYards > 0.f))
            return true;
        return float(limitSeconds) > (distanceYards / yardsPerSecond) * margin;
    }

    // A timed quest that already failed can be dropped and taken again.
    // Anything still in progress, or already rewarded, stays.
    inline bool RetryFailedTimedQuest(uint32 limitTime, bool failed, bool rewarded)
    {
        return limitTime > 0 && failed && !rewarded;
    }

    // A self-cast item spell that names a nearby gameobject. The id comes from
    // that spell, not from a quest-id exception.
    inline bool SelfCastItemTargetsObject(bool targetsCaster, uint32 requiredGameObject, uint32 objectEntry)
    {
        return targetsCaster && requiredGameObject != 0 && requiredGameObject == objectEntry;
    }

    // One destination is every spawn of that object. An empty or busy spawn
    // must not cool the others down. Reaching a spawn and still gaining no
    // credit keeps the normal cooldown, and a route that never arrives does too.
    inline bool SuppressWholeEntry(bool gameObjectDestination, bool routeFailure, bool spawnUnavailable)
    {
        if (routeFailure)
            return true;
        if (gameObjectDestination && spawnUnavailable)
            return false;
        return true;
    }

    // The trip already in progress is still short. A different objective does
    // not replace it. A finished count does.
    inline bool KeepPartialObjective(bool sameDestination, uint32 have, uint32 need)
    {
        return sameDestination && need > have;
    }

    // LimitTime already running out, and the quest can be turned in.
    inline bool TimedTurnInFirst(uint32 limitTime, bool canTurnIn)
    {
        return limitTime > 0 && canTurnIn;
    }
}
}
