#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>

// QUEST_ITEM_USE_20261122
// Generic rules for using carried quest items. Pure value code, no Player,
// Quest, SpellEntry or database access (tests/QuestItemUseTest.cpp).
//
// The existing mechanisms stay the source of truth:
//   - QuestItemChain (M2), QuestLockKeyUse and QuestRitualSummon keep their
//     own registries and range rules;
//   - UseAction::UseItemInternal stays the only cast path;
//   - UseAction::UseQuestGiverItem stays the only quest-start path.
// This file adds what was missing around them:
//   1. quest start items: a deterministic trigger instead of a 1/20 random
//      maintenance roll at relevance 0.9;
//   2. a spell_script_target link (item spell -> creature / corpse /
//      gameobject) for quest objectives, with travel points only where the
//      objective itself has no spawn;
//   3. reservation: items those rules need are never sold or destroyed;
//   4. failure memory: strikes, then a bounded cooldown for that item use;
//      native progress invalidates it before another attempt is gated;
//   5. a group follower uses its own item only where it already stands.
// No quest, item, spell or creature id appears anywhere in these rules.
namespace ai
{
namespace quest_item_use
{
    using uint8 = std::uint8_t;
    using uint32 = std::uint32_t;
    using int32 = std::int32_t;

    // spell_script_target.type (core SpellMgr.h).
    constexpr uint8 kTargetGameObject = 0;
    constexpr uint8 kTargetCreature = 1;
    constexpr uint8 kTargetDead = 2;

    // Objective index used for a quest start item in the failure memory.
    constexpr uint8 kStartObjective = 7;

    // ------------------------------------------------------------------
    // spell_script_target links
    // ------------------------------------------------------------------
    struct ScriptLink
    {
        uint32 questId = 0;
        uint8 objective = 0;      // 0..3
        uint32 itemId = 0;        // carried item (SrcItem / ReqSource / ReqItem)
        uint32 spellId = 0;       // the item's on-use spell
        int32 target = 0;         // signed entry: gameobject < 0, creature > 0
        uint8 type = kTargetCreature;
        float range = 0.f;        // core search radius for the script target
        bool direct = false;      // target is the objective entry itself
        bool Valid() const { return questId && objective < 4 && itemId && spellId && target != 0 && range > 0.f; }
    };

    // Does this spell_script_target row name this signed entry?
    inline bool ScriptTargetMatches(uint8 type, uint32 targetEntry, int32 signedEntry)
    {
        if (!targetEntry || signedEntry == 0)
            return false;
        if (type == kTargetGameObject)
            return signedEntry < 0 && uint32(-signedEntry) == targetEntry;
        if (type == kTargetCreature || type == kTargetDead)
            return signedEntry > 0 && uint32(signedEntry) == targetEntry;
        return false;
    }

    inline int32 SignedTarget(uint8 type, uint32 targetEntry)
    {
        if (!targetEntry || targetEntry > 0x7FFFFFFFu)
            return 0;
        return type == kTargetGameObject ? -int32(targetEntry) : int32(targetEntry);
    }

    // Keep a link? Objectives that an existing registry already handles
    // (ritual, lock key, item chain) stay with that registry. A target that is
    // not the objective entry only becomes a link (and a travel point) when
    // the objective entry has no spawn of its own: otherwise the normal
    // objective travel already reaches it.
    inline bool KeepLink(bool direct, bool objectiveHasSpawns, bool targetHasSpawns, bool coveredElsewhere)
    {
        if (coveredElsewhere || !targetHasSpawns)
            return false;
        return direct || !objectiveHasSpawns;
    }

    // Which unit state the core accepts for the script target
    // (Spell::CheckScriptTargeting): type DEAD wants a corpse, CREATURE a
    // living unit. Gameobjects carry no state here.
    inline bool TargetStateOk(uint8 type, bool alive, bool corpse)
    {
        if (type == kTargetDead)
            return corpse;
        if (type == kTargetCreature)
            return alive;
        return true;
    }

    // Spell::SetTargetMap searches script targets within the effect radius
    // (else the spell's max range). Standing close never hurts that search,
    // so the bot stands within min(reach, cap): the same 8 yards the ritual
    // circle uses, and never farther than the spell reaches.
    constexpr float kScriptStandYards = 8.f;
    inline float ScriptUseRange(float spellReach, float fallback)
    {
        float const reach = spellReach > 0.f ? spellReach : fallback;
        if (reach <= 0.f)
            return 0.f;
        return reach < kScriptStandYards ? reach : kScriptStandYards;
    }

    // A creature link of type DEAD needs the corpse, not a living spawn.
    inline bool SearchCorpse(uint8 type)
    {
        return type == kTargetDead;
    }

    // ------------------------------------------------------------------
    // quest start items
    // ------------------------------------------------------------------
    // Use a carried start item now?
    inline bool StartItemUsable(uint32 startQuest, bool canTake, bool canAdd, bool realPlayerMaster,
        bool inCombat, bool coolingDown)
    {
        return startQuest != 0 && canTake && canAdd && !realPlayerMaster && !inCombat && !coolingDown;
    }

    // Keep a start item while its quest is still ahead of the bot: not in
    // the log, not rewarded, and the class/race fit. Level does not count:
    // a level-gated start item is kept until the bot is high enough.
    inline bool StartItemReserved(uint32 startQuest, bool questInLog, bool rewarded, bool classAndRaceFit)
    {
        return startQuest != 0 && !questInLog && !rewarded && classAndRaceFit;
    }

    // ------------------------------------------------------------------
    // group followers
    // ------------------------------------------------------------------
    // The normal path runs only in WORK. A follower in a bot-led group never
    // reaches WORK on its own target (the follow leash wins), so it may use
    // its item where it already stands. It never walks away for it, and a
    // follower of a real player keeps obeying that player.
    inline bool ItemUseStatusAllowed(bool work, bool groupFollower, bool realPlayerMaster, float pointDistance, float useRange)
    {
        if (work)
            return true;
        if (!groupFollower || realPlayerMaster || useRange <= 0.f)
            return false;
        return pointDistance >= 0.f && pointDistance <= useRange;
    }

    // Move toward the use point? Never for the follower case.
    inline bool MayMoveForUse(bool work)
    {
        return work;
    }

    // ------------------------------------------------------------------
    // failure memory
    // ------------------------------------------------------------------
    // Which use points keep a failure memory. A gameobject or a corpse is
    // only ever reached for the item; a living creature objective is also a
    // kill, and "no usable item there" must not cool that kill down.
    inline bool RememberFailures(int32 signedEntry, bool wantsCorpse)
    {
        return signedEntry < 0 || wantsCorpse;
    }

    constexpr uint32 kStrikesPerCycle = 3;
    constexpr uint32 kBackoff1 = 5 * 60;
    constexpr uint32 kBackoff2 = 15 * 60;
    constexpr uint32 kBackoff3 = 60 * 60;
    // QUEST_ACTIVITY_20261125: retain bounded retries for the failed item,
    // using the existing one-hour cap for every quest, not a six-hour rest.
    constexpr uint32 kRestSeconds = kBackoff3;
    // Class quests keep the same one-hour cap.
    constexpr uint32 kClassQuestCap = kBackoff3;

    inline uint32 BackoffSeconds(uint32 cycle, bool classQuest)
    {
        switch (cycle)
        {
            case 0: return 0;
            case 1: return kBackoff1;
            case 2: return kBackoff2;
            case 3: return kBackoff3;
            default: return classQuest ? kClassQuestCap : kRestSeconds;
        }
    }

    enum class Outcome : uint8
    {
        Progress,   // the objective moved since the last attempt
        Attempted,  // first cast, waiting for credit
        Strike,     // failed cast, or a cast that gave no credit
        Cooldown,   // strike limit reached, cooling down now
        Waiting     // QUEST_ITEM_CAST_STOP_20261122: nothing failed, the bot waits (no strike)
    };

    struct Attempt
    {
        uint32 strikes = 0;
        uint32 cycle = 0;
        uint32 lastHave = 0;
        bool seen = false;
        bool castPending = false;    // a cast went through and its credit is still awaited
        std::time_t until = 0;       // cooldown end
        std::time_t last = 0;        // last attempt
        uint32 interrupts = 0;       // QUEST_ITEM_CAST_STOP_20261122: casts that did not finish
        std::time_t lastCast = 0;    // last cast that started
        uint8 lastWaitReason = 0xFF; // diagnostics throttle for waiting lines
        std::time_t lastWaitLog = 0;
    };

    // ------------------------------------------------------------------
    // QUEST_ITEM_CAST_STOP_20261122: why an item use did not happen, or
    // did. Waiting reasons are no failure: the item is cooling down after a
    // finished cast, the bot still moves, another cast runs, or the summoned
    // objective creature is alive and has to be killed first.
    // ------------------------------------------------------------------
    enum class UseReason : uint8
    {
        Cast,          // the cast started
        ItemCooldown,  // item or spell cooldown (after a finished cast)
        Moving,        // still moving / spline running: stop first
        InProgress,    // another cast is running
        NotReady,      // SPELL_FAILED_NOT_READY / ITEM_NOT_READY
        Interrupted,   // the previous cast did not finish
        SummonAlive,   // objective creature alive at the use point: kill it
        SpellFailed,   // the core refused the cast (target, focus, reagent ...)
        NoItem,        // no eligible item at the use point
        NoTarget       // nothing to use the item on at the use point
    };

    inline bool IsWaitReason(UseReason r)
    {
        switch (r)
        {
            case UseReason::ItemCooldown:
            case UseReason::Moving:
            case UseReason::InProgress:
            case UseReason::NotReady:
            case UseReason::SummonAlive:
                return true;
            default:
                return false;
        }
    }

    inline char const* ReasonName(UseReason r)
    {
        switch (r)
        {
            case UseReason::Cast: return "cast";
            case UseReason::ItemCooldown: return "cooldown";
            case UseReason::Moving: return "moving";
            case UseReason::InProgress: return "in_progress";
            case UseReason::NotReady: return "not_ready";
            case UseReason::Interrupted: return "interrupted";
            case UseReason::SummonAlive: return "summon_alive";
            case UseReason::SpellFailed: return "spell_failed";
            case UseReason::NoItem: return "no_usable_item";
            case UseReason::NoTarget: return "no_target";
        }
        return "?";
    }

    // Unfinished casts count as one strike only every this many times.
    constexpr uint32 kInterruptsPerStrike = 4;
    // A waiting line in the diagnostics repeats at most this often per
    // reason (a bot can wait a whole item cooldown at the use point).
    constexpr std::time_t kWaitLogSeconds = 15;
    // Kill-first search beyond the item search range around the bot.
    constexpr float kKillFirstExtraYards = 20.f;

    inline bool LogWaiting(Attempt& a, UseReason reason, std::time_t now)
    {
        if (a.lastWaitReason == uint8(reason) && now - a.lastWaitLog < kWaitLogSeconds)
            return false;
        a.lastWaitReason = uint8(reason);
        a.lastWaitLog = now;
        return true;
    }

    // Stop first, cast on a later tick: never cast from a moving bot.
    inline bool MustStopBeforeCast(bool moving, bool splineActive)
    {
        return moving || splineActive;
    }

    // The action keeps the cast time UseItemInternal measured, at least
    // the global cooldown. Was always the global cooldown, so the next
    // action (a move) broke a longer cast.
    inline uint32 KeepCastDuration(uint32 castMs, uint32 globalCoolDown)
    {
        return castMs > globalCoolDown ? castMs : globalCoolDown;
    }

    // MoveTo2: a running quest-item cast is not broken by ordinary bot
    // movement. A player order, a reaction (danger, avoid), combat or a
    // real player's bot still interrupts it. Same rule as the Hearthstone.
    inline bool ProtectQuestItemCast(bool questItemCast, bool playerDirected, bool react, bool inCombat,
        bool realPlayer, bool realPlayerMaster)
    {
        return questItemCast && !playerDirected && !react && !inCombat && !realPlayer && !realPlayerMaster;
    }

    // The objective is a kill of objectiveEntry and the item is used at
    // another target (a gameobject, or another creature): when such a
    // creature is alive and free near the use point, the item made it (or
    // it walked in). Killing it is the next step, not another cast.
    inline bool KillSummonedFirst(int32 destEntry, int32 objectiveEntry, bool objectiveOpen, bool aliveNear)
    {
        if (objectiveEntry <= 0 || !objectiveOpen || !aliveNear)
            return false;
        return destEntry != objectiveEntry;
    }

    // Grind: the native kill objective takes precedence over its use point
    // (GO or another creature). A loot-only creature trip keeps its entry.
    inline int32 ActiveKillEntry(int32 destEntry, int32 objectiveEntry)
    {
        return objectiveEntry > 0 ? objectiveEntry : (destEntry > 0 ? destEntry : 0);
    }

    // Native KilledMonsterCredit accepts positive creature objectives without
    // ReqSpell. Travel spawn availability is unrelated to this live counter.
    // QUEST_ITEM_KILL_HANDOFF_20261122
    inline bool NeedsKill(bool incomplete, bool rewarded, int32 entry, uint32 spell, uint32 have, uint32 need)
    {
        return incomplete && !rewarded && entry > 0 && spell == 0 && have < need;
    }

    inline bool ObjectiveOpen(bool incomplete, bool rewarded, uint32 items, uint32 needItems,
        uint32 credits, uint32 needCredits)
    {
        return incomplete && !rewarded && (items < needItems || credits < needCredits);
    }

    // Finish the active summoned kill before unrelated quest mobs. Within
    // either class keep the existing nearest-creature choice.
    inline bool PreferKillTarget(bool candidateActive, bool currentActive, float distance, float currentDistance)
    {
        return candidateActive != currentActive ? candidateActive : distance < currentDistance;
    }

    inline bool CoolingDown(Attempt const& a, std::time_t now)
    {
        return a.until > now;
    }

    // castOk: UseItemInternal started the cast (or AddQuest for start items).
    // have: the objective counter now (item or creature/GO count).
    // Attempts closer together than this count as one strike: a cast that
    // fails because the previous one is still finishing, or a retry on the
    // next tick, must not burn the whole cycle within seconds.
    constexpr std::time_t kStrikeSpacingSeconds = 5;

    // QUEST_ITEM_CAST_STOP_20261122: classified attempt. cooldownSeconds =
    // the item spell's own cooldown (0 = none): a new cast inside it means
    // the previous one never finished (the core sets the cooldown only on a
    // finished cast), which counts as an interruption, not a failed cast.
    inline Outcome Record(Attempt& a, UseReason reason, uint32 have, std::time_t now, bool classQuest,
        uint32 cooldownSeconds)
    {
        bool const castOk = reason == UseReason::Cast;
        if (a.seen && have > a.lastHave)
        {
            a.last = now;
            a.lastHave = have;
            a.strikes = 0;
            a.cycle = 0;
            a.interrupts = 0;
            a.castPending = castOk;
            a.lastCast = castOk ? now : 0;
            a.until = 0;
            return Outcome::Progress;
        }
        a.seen = true;
        a.lastHave = have;

        // Waiting is no attempt: a.last stays, so strike spacing is untouched.
        if (IsWaitReason(reason))
            return Outcome::Waiting;

        bool interrupted = reason == UseReason::Interrupted;
        if (castOk && a.castPending && cooldownSeconds > 0 && a.lastCast > 0 &&
            now - a.lastCast < std::time_t(cooldownSeconds))
            interrupted = true;
        if (castOk)
            a.lastCast = now;
        if (interrupted)
        {
            if (castOk)
                a.castPending = true;
            if (++a.interrupts < kInterruptsPerStrike)
                return Outcome::Waiting;
            a.interrupts = 0;
            // falls through to one strike
        }

        std::time_t const previous = a.last;
        a.last = now;

        if (!interrupted && castOk && !a.castPending)
        {
            a.castPending = true;
            return Outcome::Attempted;
        }

        if (a.strikes > 0 && now - previous < kStrikeSpacingSeconds)
            return Outcome::Strike; // same burst: not counted again

        ++a.strikes;
        if (a.strikes < kStrikesPerCycle)
            return Outcome::Strike;

        a.strikes = 0;
        a.castPending = false;
        ++a.cycle;
        a.until = now + std::time_t(BackoffSeconds(a.cycle, classQuest));
        return Outcome::Cooldown;
    }

    // Old form (start items and the existing tests): a cast that started,
    // or a plain failure.
    inline Outcome Record(Attempt& a, bool castOk, uint32 have, std::time_t now, bool classQuest)
    {
        return Record(a, castOk ? UseReason::Cast : UseReason::SpellFailed, have, now, classQuest, 0);
    }

    // A start item that was accepted is done: nothing to remember.
    inline bool ForgetAfterStart(bool accepted)
    {
        return accepted;
    }

    inline char const* OutcomeName(Outcome o)
    {
        switch (o)
        {
            case Outcome::Progress: return "progress";
            case Outcome::Attempted: return "attempted";
            case Outcome::Strike: return "strike";
            case Outcome::Cooldown: return "cooldown";
            case Outcome::Waiting: return "wait";
        }
        return "?";
    }

    // Memory key: quest (24 bits are plenty), objective, item.
    inline std::uint64_t Key(uint32 questId, uint8 objective, uint32 itemId)
    {
        return (std::uint64_t(questId) << 36) | (std::uint64_t(objective & 0xF) << 32) | std::uint64_t(itemId);
    }
}
}
