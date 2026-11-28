#pragma once

#include "LocalPullSafety.h"
#include "DeathLoopGuard.h"
#include "TestbotLeveling.h"
#include "strategy/values/DeadValues.h"

namespace ai { namespace local_pull {
inline bool Applies(PlayerbotAI* ai)
{
    return sPlayerbotAIConfig.testbotLeveling.pullGuard && ai->GetBot()->IsAlive() &&
        !ai->GetBot()->IsInCombat() && !ai->IsStateActive(BotState::BOT_STATE_COMBAT) &&
        UsesConsistentDeathRecovery(ai);
}

inline Point Position(Unit const* unit)
{
    return {unit->GetPositionX(), unit->GetPositionY(), unit->GetPositionZ()};
}

// A decision-local view of an EXISTING target cache. Resolve positions live:
// moving mobs are not frozen in a second cache. All access is on the map owner.
class Assessment
{
public:
    Assessment(PlayerbotAI* ai, std::list<ObjectGuid> const& targets)
        : bot(ai->GetBot()), now(time(nullptr))
    {
        AiObjectContext* context = ai->GetAiObjectContext();
        death = sPlayerbotAIConfig.deathLoop.enabled && context->HasValue("death loop") ?
            AI_VALUE(DeathLoopState*, "death loop") : nullptr;
        bool const cautious = (death && death->HasActiveZone(now)) ||
            (sPlayerbotAIConfig.testbotLeveling.enabled && context->HasValue("testbot leveling") &&
             AI_VALUE(testbot_leveling::State*, "testbot leveling")->IsCautious(now));
        limits = testbot_leveling::LimitsFor(cautious, sPlayerbotAIConfig.testbotLeveling);
        // Worn gear or incomplete recovery never buys an extra opponent.
        if (!AI_VALUE(bool, "can fight equal") || bot->GetHealthPercent() < limits.restHealthPct)
            limits.maxAdds = 0;
        if (bot->GetPowerType() == POWER_MANA && bot->GetMaxPower(POWER_MANA) &&
            uint64(bot->GetPower(POWER_MANA))*100 < uint64(bot->GetMaxPower(POWER_MANA))*limits.restManaPct)
            limits.maxAdds = 0;

        // Match RouteSafety/recovery ownership: immutable membership snapshot,
        // player-holder lifetime lock, and only read health on this same map.
        if (auto roster = bot->GetRouteRoster())
        {
            HashMapHolder<Player>::ReadGuard guard(HashMapHolder<Player>::GetLock());
            auto const& players = HashMapHolder<Player>::GetContainer();
            unsigned visited = 0;
            for (ObjectGuid const& guid : roster->members)
            {
                if (++visited > MaxCandidates)
                    break;
                auto const found = players.find(guid);
                Player* member = found != players.end() ? found->second : nullptr;
                if (member && member != bot && member->IsInWorld() && member->GetMap() == bot->GetMap() &&
                    member->IsAlive() && member->GetHealthPercent() >= limits.restHealthPct &&
                    member->IsWithinDistInMap(bot, 30.0f))
                    ++groupNear;
            }
        }
        complete = targets.size() <= MaxMobs;
        unsigned visited = 0;
        for (ObjectGuid const& guid : targets)
        {
            if (visited++ == MaxMobs)
                break;
            Creature* creature = ai->GetCreature(guid);
            if (creature && creature->IsInWorld() && creature->GetMap() == bot->GetMap() &&
                creature->IsAlive() && !creature->IsCritter() && !creature->IsInEvadeMode())
                mobs[count++] = creature;
        }
    }

    bool Empty() const { return complete && !count && !(death && death->HasActiveZone(now)); }
    std::uint32_t Limit() const { return limits.maxAdds + groupNear; }
    bool LevelAllowed(Unit* target, bool quest) const
    {
        return testbot_leveling::JudgeTarget(true, sPlayerbotAIConfig.testbotLeveling, false,
            int32(target->GetLevel())-int32(bot->GetLevel()), quest, 0, groupNear, limits) ==
            testbot_leveling::PullVerdict::Allow;
    }

    Risk Evaluate(Creature* target)
    {
        for (std::size_t i = 0; i < assessed; ++i)
            if (results[i].first == target)
                return results[i].second;
        if (assessed == MaxCandidates || !complete)
            return {};
        Risk risk{0, true, death && death->ZoneAt(bot->GetMapId(), target->GetPositionX(),
            target->GetPositionY(), now, sPlayerbotAIConfig.deathLoop.avoidRadius)};
        float const familyRange = sWorld.getConfig(CONFIG_FLOAT_CREATURE_FAMILY_ASSISTANCE_RADIUS);
        float const helpRange = target->GetCreatureInfo()->call_for_help_range;
        for (std::size_t i = 0; i < count; ++i)
        {
            Creature* other = mobs[i];
            if (other == target)
                continue;
            bool const aggro = Aggressive(other) &&
                other->IsWithinDistInMap(target, other->GetAttackDistance(bot) + Clearance);
            bool const assist = (familyRange > 0 && other->IsWithinDistInMap(target, familyRange) &&
                other->CanAssistTo(target, bot)) || (helpRange > 0 &&
                other->IsWithinDistInMap(target, helpRange) && other->CanAssistTo(target, bot, false));
            // Native assistance requires LOS to the caller; no raycasts on
            // distant pairs, and never a Cell::Visit or a PathFinder here.
            if ((aggro || assist) && other->IsWithinLOSInMap(target))
            {
                // Enough evidence to reject: extra LOS checks cannot make
                // this pull admissible. Safe candidates still get exact counts.
                if (++risk.adds > Limit())
                    break;
            }
        }
        results[assessed++] = {target, risk};
        return risk;
    }

    // Fraction of an already generated segment that can be kept. The outer
    // clipper caps segment count; the shared assessment caps native pairs.
    float WalkFraction(Point from, Point to)
    {
        if (!complete)
            return 0.0f;
        float fraction = 1.0f;
        if (death && death->WalkEntersZone(bot->GetMapId(), from.x, from.y, to.x, to.y,
            now, sPlayerbotAIConfig.deathLoop.avoidRadius))
            return 0.0f;
        for (std::size_t i = 0; i < count; ++i)
        {
            Creature* mob = mobs[i];
            if (!Aggressive(mob))
                continue;
            float const entry = Entry(from, to, Position(mob), mob->GetAttackDistance(bot) + Clearance);
            if (entry >= fraction)
                continue;
            Risk const risk = Evaluate(mob);
            if (!risk.Allowed(Limit()) || !LevelAllowed(mob, false))
                fraction = entry;
        }
        return fraction;
    }
private:
    bool Aggressive(Creature* creature) const
    {
        return creature->CanInitiateAttack() && creature->CanAttackOnSight(bot) &&
            !creature->IsInCombat() && !creature->GetCharmerOrOwnerGuid();
    }
    Player* bot;
    time_t now;
    DeathLoopState* death = nullptr;
    testbot_leveling::PullLimits limits;
    std::uint32_t groupNear = 0;
    bool complete = false;
    std::array<Creature*, MaxMobs> mobs{};
    std::size_t count = 0, assessed = 0;
    std::array<std::pair<Creature*, Risk>, MaxCandidates> results{};
};
} }
