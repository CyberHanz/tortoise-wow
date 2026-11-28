#pragma once

// Pure decision rules for the organic TESTBOT quest cycle
// (testbot-quest-progress-audit-20261024.md, R1-R4). Organic = TESTBOT
// create-prefix account with TestbotOrganicProgression, own trip (not a group
// copy, not forced, no real player master). Every rule returns the old
// behaviour when organic is false, so RNDBOT is unchanged.
//   R1 QUEST_STEP_NO_COOLDOWN_20261024  - no 60 s cooldown after a finished quest step
//   R2 QUEST_OBJECTIVE_WORK_20261024    - objective WORK: respawn grace, nearest next spawn, longer window
//   R3 QUEST_DRY_VISIT_20261024         - a dry visit needs free targets; shorter suppression
//   R4 QUEST_MOB_PRIORITY_20261024      - quest mobs first, also on the way to the objective
//   R5 QUEST_PRIORITY_R5_20261024       - grind/pastime trips do not refresh past quest work
//   R6 QUEST_RPG_FOCUS_R6_20261024      - no side rpg during objective WORK; short quest rpg delay
//   R7 QUEST_CITY_GATE_R7_20261024      - city trips from level 20, never with open quest work
//   G1 GO_DRY_VISIT_G1_20261024         - a GO visit is dry only at a ready spawn with nothing gained
//   G2 GO_REQ_ITEM_G2_20261024          - a GO objective needs its lock key / quest spell item in the bags
//   G3 GO_SAME_OBJECTIVE_G3_20261024    - after a gather with more needed: same objective, nearest ready spawn
//   G4 GO_WORK_FOCUS_G4_20261024        - R2 window / R6 focus also for GO objectives; no random pulls in GO WORK
// No core types here, so tests/OrganicQuestCycleTest.cpp builds it standalone.

#include <cstddef>
#include <cstdint>

namespace ai
{
namespace organic_quest
{
    // ---- R1 ----
    enum class StepKind : uint8_t
    {
        Other = 0,  // not a quest destination: unchanged
        Giver,
        Taker,
        Objective
    };

    // The quest step this destination stood for is done.
    //   Giver:     the quest is now in the log (or already rewarded).
    //   Taker:     the quest left the log (handed in).
    //   Objective: the quest is complete or gone, or this objective's own
    //              counter rose during this trip.
    inline bool StepSucceeded(StepKind kind, bool questInLog, bool questRewarded, bool questComplete, bool objectiveRose)
    {
        switch (kind)
        {
            case StepKind::Giver:     return questInLog || questRewarded;
            case StepKind::Taker:     return !questInLog;
            case StepKind::Objective: return questComplete || !questInLog || objectiveRose;
            default:                  return false;
        }
    }

    // A destination that turned inactive: skip the cooldown (EXPIRED, so the
    // next quest search runs now) only for an organic own trip whose step succeeded.
    inline bool SkipStepCooldown(bool organicOwnTrip, StepKind kind, bool succeeded)
    {
        return organicOwnTrip && kind != StepKind::Other && succeeded;
    }

    // ---- R2 ----
    constexpr uint32_t NO_ALIVE_GRACE_MS = 30 * 1000;           // same length as the F5 grace
    constexpr uint32_t ORGANIC_OBJECTIVE_WORK_MS = 150 * 1000;  // instead of the 60 s SetExpireFast window

    // Working on a kill objective with no living creature of the entry in
    // sight. Old rule: inactive at once. Organic: wait out a short respawn grace.
    inline bool NoAliveKeepsActive(bool organicOwnWork, uint32_t workElapsedMs, uint32_t graceMs = NO_ALIVE_GRACE_MS)
    {
        return organicOwnWork && workElapsedMs < graceMs;
    }

    // Length of one WORK window at a quest objective.
    inline uint32_t ObjectiveWorkWindowMs(bool organicOwnObjective, uint32_t baseMs)
    {
        if (!organicOwnObjective)
            return baseMs;
        return baseMs > ORGANIC_OBJECTIVE_WORK_MS ? baseMs : ORGANIC_OBJECTIVE_WORK_MS;
    }

    // A WORK at an objective that ended without success: organic trips go to
    // EXPIRED so the refresh moves on to the next spawn instead of cooling down.
    inline bool ExpireInsteadOfCooldown(bool organicOwnTrip, bool objectiveWork)
    {
        return organicOwnTrip && objectiveWork;
    }

    // Refresh of an objective: index of the nearest usable point that is not
    // the current or the previous one. -1: none (caller keeps the old random pick).
    struct PointCandidate
    {
        float sqDistance = 0.f;  // to the bot
        bool usable = false;     // same map, level/start-zone/GO checks passed
        bool excluded = false;   // the current or the previous target point
    };

    inline int32_t NearestOtherPoint(PointCandidate const* points, size_t count)
    {
        int32_t best = -1;
        for (size_t i = 0; i < count; ++i)
        {
            if (!points[i].usable || points[i].excluded)
                continue;
            if (best < 0 || points[i].sqDistance < points[best].sqDistance)
                best = int32_t(i);
        }
        return best;
    }

    // ---- R3 ----
    // A visit only counts as dry if there was something to kill: a free
    // (untapped) creature of the entry was seen during this WORK. Respawn waits
    // and crowding by other bots do not suppress the objective for an organic bot.
    inline bool CountsAsDryVisit(bool organicOwnTrip, bool sawFreeTarget)
    {
        return !organicOwnTrip || sawFreeTarget;
    }

    constexpr uint32_t ORGANIC_DRY_BASE_MS = 3 * 60 * 1000;   // was 10 min
    constexpr uint32_t ORGANIC_DRY_MAX_MS = 20 * 60 * 1000;   // was 60 min

    // ---- R4 ----
    constexpr float TRAVEL_ATTACK_RANGE = 40.0f;

    // Grind target choice while working on (or walking to) the bot's own
    // kill objective: a free creature needed for a quest wins over any other.
    inline bool PreferQuestTarget(bool organicObjectiveContext, bool haveQuestCandidate)
    {
        return organicObjectiveContext && haveQuestCandidate;
    }

    // On the way to the objective: pull a creature the quest needs instead of
    // walking past it to the exact spawn point.
    inline bool AttackWhileTravelling(bool organicObjectiveTravel, bool neededForQuest, float distance, float range = TRAVEL_ATTACK_RANGE)
    {
        return organicObjectiveTravel && neededForQuest && distance <= range;
    }

    // ---- G1 ---- GO_DRY_VISIT_G1_20261024
    // A quest gameobject WORK that ends (timeout / inactive) without moving the
    // objective counter. For an organic bot it is a dry visit only when the
    // spawn was ready (present, spawned, not in use), nothing was gathered and
    // no interaction is still running or just happened: a cast, a pending loot
    // window, a released gather, or a GO use / quest item use within the grace
    // (cast time plus the server's late credit). Everything else is a respawn
    // wait or a success and is never recorded. Non-organic: never dry, the old
    // per-spawn 30 s mark stays the only effect.
    constexpr uint32_t GO_INTERACTION_GRACE_MS = 15 * 1000;

    inline bool RecentGoInteraction(uint32_t nowMs, uint32_t lastInteractionMs, uint32_t graceMs = GO_INTERACTION_GRACE_MS)
    {
        // 0 = never. Unsigned difference, so a wrapped timer still works.
        return lastInteractionMs != 0 && uint32_t(nowMs - lastInteractionMs) < graceMs;
    }

    inline bool GoVisitCountsAsDry(bool organicOwnTrip, bool spawnReady, bool gathered, bool interactionActive)
    {
        return organicOwnTrip && spawnReady && !gathered && !interactionActive;
    }

    // ---- G2 ---- GO_REQ_ITEM_G2_20261024
    // Resolved once per quest gameobject destination when the destinations are
    // built; at run time only a bag count for the few listed items.
    // Lock key: only a lock whose every used slot is an item key (type 1). A
    // lock with a skill or a plain open slot can be opened another way, so it
    // adds no requirement.
    constexpr uint8_t LOCK_SLOT_NONE = 0;
    constexpr uint8_t LOCK_SLOT_ITEM = 1;

    inline bool LockNeedsKeyItem(uint8_t const* slotTypes, size_t count)
    {
        bool anyItem = false;
        for (size_t i = 0; i < count; ++i)
        {
            if (slotTypes[i] == LOCK_SLOT_NONE)
                continue;
            if (slotTypes[i] != LOCK_SLOT_ITEM)
                return false;
            anyItem = true;
        }
        return anyItem;
    }

    // A spell-cast objective on this gameobject (ReqCreatureOrGOId < 0 equal to
    // the destination entry, ReqSpell set): the quest items whose use spell is
    // that ReqSpell are the requirement. None found: no requirement.
    inline bool SpellObjectiveOnGameObject(int32_t reqCreatureOrGo, int32_t destinationEntry, uint32_t reqSpell)
    {
        return reqCreatureOrGo < 0 && reqCreatureOrGo == destinationEntry && reqSpell != 0;
    }

    // Each list is any-of; an empty list is no requirement. Organic only.
    inline bool RequiredItemsMet(bool organic, bool keyListEmpty, bool hasAnyKey, bool spellListEmpty, bool hasAnySpellItem)
    {
        if (!organic)
            return true;
        return (keyListEmpty || hasAnyKey) && (spellListEmpty || hasAnySpellItem);
    }

    // ---- G3 ---- GO_SAME_OBJECTIVE_G3_20261024
    // A gather landed and the objective still needs more: stay on the same
    // objective and walk to its nearest ready spawn nearby, instead of a new
    // random search. Only spawns within this range (squared distance, one pass
    // over the destination's points, on a gather only). None: the old search.
    constexpr float GATHER_NEXT_SPAWN_RANGE = 150.f;

    inline bool KeepGatherObjective(bool organicOwnTrip, bool objectiveStillNeeded, bool haveReadyPoint)
    {
        return organicOwnTrip && objectiveStillNeeded && haveReadyPoint;
    }

    // ---- G4 ---- GO_WORK_FOCUS_G4_20261024
    // TravelTarget::IsOrganicOwnObjective now covers quest gameobject
    // objectives too, so the R2 work window, the R6 rpg focus and the R4 quest
    // mob preference apply to them. During its own GO WORK an organic bot does
    // not start a fight with a random mob ("attack anything"): only a creature
    // that is attacking it, or one a quest needs within the R4 range. Real
    // combat (aggro) is the combat engine's and is not touched.
    // With the longer window a WORK at a spawn that another player emptied
    // would idle up to 150 s. After the interaction grace, and with nothing
    // running, an organic bot's GO WORK at a spawn that is not ready ends as a
    // respawn wait (never dry, the spawn gets the old 30 s mark).
    inline bool EndGatherWorkOnDownSpawn(bool organicGatherWork, uint32_t workElapsedMs, bool interactionActive)
    {
        return organicGatherWork && workElapsedMs >= GO_INTERACTION_GRACE_MS && !interactionActive;
    }

    inline bool AttackDuringGatherWork(bool organicGatherWork, bool targetAttacksBot, bool neededForQuest, float distance,
        float range = TRAVEL_ATTACK_RANGE)
    {
        if (!organicGatherWork)
            return true;
        return targetAttacksBot || (neededForQuest && distance <= range);
    }

    // ---- R5 ---- QUEST_PRIORITY_R5_20261024
    // The refresh of a travel target (6.7) runs before the quest requests
    // (hand-in 6.66, quest travel 6.36). Kind of the current destination:
    enum class RefreshKind : uint8_t
    {
        Keep = 0,  // quest steps and real needs (repair, vendor, AH, trainer, mail): unchanged
        Grind,     // grind; the money grind's condition stays true on a refresh
        Pastime    // generic rpg, explore, gathering, boss
    };

    // Skip the refresh of an organic own trip. A grind trip never extends
    // itself (the ordinary grind already fails on "is travel refresh"); a
    // pastime trip does not extend while a finished quest waits for its hand-in.
    // The trip then ends normally and the request triggers pick again.
    inline bool SkipTargetRefresh(bool organicOwnTrip, RefreshKind kind, bool hasQuestToTurnIn)
    {
        if (!organicOwnTrip)
            return false;
        switch (kind)
        {
            case RefreshKind::Grind:   return true;
            case RefreshKind::Pastime: return hasQuestToTurnIn;
            default:                   return false;
        }
    }

    // ---- R6 ---- QUEST_RPG_FOCUS_R6_20261024
    // While an organic bot works on its own kill/collect objective (WORK), an
    // rpg target is only picked when it is the travel target itself or offers
    // a quest step (accept, hand-in, quest item use) or a real need (repair,
    // sell). Everything else waits until the objective work ends.
    inline bool RpgTargetAllowedInObjectiveWork(bool organicObjectiveWork, bool isTravelTarget, bool questOrNeedInteraction)
    {
        return !organicObjectiveWork || isTravelTarget || questOrNeedInteraction;
    }

    // Pause after accepting or handing in a quest by rpg. Organic solo bots
    // use the short pause that group members already get (RpgDelay / 5).
    constexpr uint32_t ORGANIC_QUEST_RPG_DELAY_DIVISOR = 5;

    inline uint32_t QuestRpgDelayMs(bool organicSolo, uint32_t rpgDelayMs)
    {
        return organicSolo ? rpgDelayMs / ORGANIC_QUEST_RPG_DELAY_DIVISOR : rpgDelayMs;
    }

    // ---- R7 ---- QUEST_CITY_GATE_R7_20261024
    // The hourly city trip ("should travel named::city", 6.85) outranks every
    // quest request. Organic bots take it only from this level on, and never
    // while a quest can be handed in or a quest in the log still has open
    // objectives the quest search can serve.
    constexpr uint32_t ORGANIC_CITY_MIN_LEVEL = 20;

    inline bool AllowCityTrip(bool organic, uint32_t level, bool hasQuestToTurnIn, bool openQuestWork)
    {
        if (!organic)
            return true;
        return level >= ORGANIC_CITY_MIN_LEVEL && !hasQuestToTurnIn && !openQuestWork;
    }
}
}
