
#include "playerbot/playerbot.h"
#include "PossibleTargetsValue.h"
#include "PossibleAttackTargetsValue.h"
#include "FreeMoveValues.h"

#include "BgAiMeasure.h"
#include "playerbot/AiValueMemo.h"
#include "playerbot/ServerFacade.h"
#include "Maps/GridNotifiers.h"
#include "Maps/GridNotifiersImpl.h"
#include "Maps/CellImpl.h"

#include <cstring>

using namespace ai;
using namespace MaNGOS;

namespace
{
    uint64_t TargetScanFingerprint(std::list<Unit*> const& targets, uint64_t count)
    {
        // Mix full GUIDs in native list order, including duplicate entries.
        uint64_t fingerprint = 14695981039346656037ULL ^ count;
        for (Unit const* target : targets)
        {
            uint64_t const guid = target ? target->GetObjectGuid().GetRawValue() : 0;
            fingerprint = (fingerprint ^ guid) * 1099511628211ULL;
        }
        return fingerprint;
    }

    void ObserveTargetScan(BgAi::TargetScanStats& stats, uint64_t epoch, uint64_t guid,
                           float radius, uint64_t scanNs, uint64_t fingerprint, uint64_t count)
    {
        if (!epoch || epoch != value_memo::ActiveEpoch())
        {
            ++stats.outside_window;
            return;
        }

        struct Entry
        {
            uint64_t guid;
            uint64_t fingerprint;
            uint64_t count;
            uint32_t radiusBits;
        };
        struct SeenScans
        {
            uint64_t epoch = 0;
            unsigned size = 0;
            Entry entries[32];
        };
        static thread_local SeenScans seen;
        if (seen.epoch != epoch)
        {
            seen.epoch = epoch;
            seen.size = 0;
        }

        uint32_t radiusBits;
        static_assert(sizeof(radiusBits) == sizeof(radius));
        std::memcpy(&radiusBits, &radius, sizeof(radiusBits));
        for (unsigned i = 0; i < seen.size; ++i)
        {
            Entry const& first = seen.entries[i];
            if (first.guid == guid && first.radiusBits == radiusBits)
            {
                ++stats.repeat;
                stats.repeat_ns += scanNs;
                if (first.fingerprint == fingerprint && first.count == count)
                    ++stats.repeat_match;
                else
                {
                    ++stats.repeat_mismatch;
                    stats.mismatch_ns += scanNs;
                }
                return;
            }
        }
        if (seen.size == sizeof(seen.entries) / sizeof(seen.entries[0]))
        {
            ++stats.overflow;
            return;
        }
        seen.entries[seen.size++] = {guid, fingerprint, count, radiusBits};
        ++stats.first;
    }
}

std::list<ObjectGuid> PossibleTargetsValue::Calculate()
{
    BgAi::TargetScanStats* diag = nullptr;
    if (BgAi::targetScanDiagEnabled.load(std::memory_order_relaxed))
    {
        if (auto* batch = BgAi::Current(); batch && name == "possible targets")
        {
            auto const variant = !qualifier.empty() ? BgAi::TargetScanVariant::Qualified :
                ignoreLos ? BgAi::TargetScanVariant::NoLos : BgAi::TargetScanVariant::Plain;
            diag = &batch->targetScans[unsigned(variant)];
        }
    }
    uint64_t const calcStart = diag ? BgAi::SteadyNs() : 0;

    float rangeCheck = range;
    bool shouldIgnoreValidate = false;
    if (!qualifier.empty())
    {
        rangeCheck = Qualified::getMultiQualifierInt(qualifier, 0, ":");
        shouldIgnoreValidate = Qualified::getMultiQualifierInt(qualifier, 1, ":");
    }

    std::list<Unit*> targets;
    uint64_t const epoch = diag ? value_memo::ActiveEpoch() : 0;
    uint64_t const scanStart = diag ? BgAi::SteadyNs() : 0;
    FindPossibleTargets(bot, targets, rangeCheck);
    uint64_t validationStart = 0;
    if (diag)
    {
        uint64_t const scanNs = BgAi::SteadyNs() - scanStart;
        diag->scan_ns += scanNs;
        uint64_t const count = targets.size();
        diag->candidates += count;
        uint64_t const fingerprint = TargetScanFingerprint(targets, count);
        ObserveTargetScan(*diag, epoch, bot->GetObjectGuid().GetRawValue(), rangeCheck, scanNs,
                          fingerprint, count);
        validationStart = BgAi::SteadyNs();
    }

    std::list<ObjectGuid> results;
    for (std::list<Unit*>::iterator i = targets.begin(); i != targets.end(); ++i)
    {
        Unit* unit = *i;
        if (unit && (shouldIgnoreValidate || AcceptUnit(unit)))
        {
            results.push_back(unit->GetObjectGuid());
        }
    }

    if (diag)
    {
        uint64_t const end = BgAi::SteadyNs();
        ++diag->scans;
        diag->validation_ns += end - validationStart;
        diag->calc_ns += end - calcStart;
    }
    return results;
}

void PossibleTargetsValue::FindUnits(std::list<Unit*> &targets)
{
    FindPossibleTargets(bot, targets, range);
}

bool PossibleTargetsValue::AcceptUnit(Unit* unit)
{
    return IsValid(unit, bot, ignoreLos);
}

void PossibleTargetsValue::FindPossibleTargets(Player* player, std::list<Unit*>& targets, float range)
{
    MaNGOS::AnyUnfriendlyUnitInObjectRangeCheck u_check(player, range);
    MaNGOS::UnitListSearcher<MaNGOS::AnyUnfriendlyUnitInObjectRangeCheck> searcher(targets, u_check);
    Cell::VisitAllObjects(player, searcher, range);
}

bool PossibleTargetsValue::IsFriendly(Unit* target, Player* player)
{
    bool friendly = false;
    if (sServerFacade.IsFriendlyTo(target, player))
    {
        friendly = true;

#ifndef MANGOSBOT_ZERO
        // Check if the target is another player in a duel/arena
        Player* targetPlayer = dynamic_cast<Player*>(target);
        if (targetPlayer)
        {
            // If the target is in an arena with the player and is not on the same team
            if (targetPlayer->InArena() && player->InArena() && (targetPlayer->GetBGTeam() != player->GetBGTeam()))
            {
                friendly = false;
            }
        }
#endif
    }

    return friendly;
}

bool PossibleTargetsValue::IsAttackable(Unit* target, Player* player)
{
    const bool inVehicle = GetBotAI(player) && GetBotAI(player)->IsInVehicle();
    return !target->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_NOT_ATTACKABLE_1) &&
           !target->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNTARGETABLE) &&
           (inVehicle || !target->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_UNINTERACTIBLE)) &&
           !target->HasAuraType(SPELL_AURA_SPIRIT_OF_REDEMPTION);
}

// DEATH_RECOVERY_CONSISTENCY_20261115: the ghost's combat leash restricts
// which targets it can choose, while nearby creatures can aggro after reclaim.
bool PossibleTargetsValue::HasReclaimAggro(Player* player)
{
    std::list<Unit*> targets;
    FindPossibleTargets(player, targets, sPlayerbotAIConfig.sightDistance);
    for (Unit* target : targets)
    {
        if (!IsValid(target, player, true, false))
            continue;

        Creature const* creature = target->ToCreature();
        if (creature && creature->IsNeutralToAll())
            continue;

        if (target->IsWithinDistInMap(player, target->GetAttackDistance(player), true, SizeFactor::None))
            return true;
    }
    return false;
}

// GRAVEYARD_SAFETY_FIX_20261115: a native healer can land away from the
// ghost. Only inspect loaded cells on the map that owns this bot update.
bool PossibleTargetsValue::HasResurrectionAggroAt(Player* player, WorldPosition const& landing)
{
    if (landing.getMapId() != player->GetMapId())
        return false;

    float const range = sPlayerbotAIConfig.sightDistance;
    auto canAggro = [&](Unit* target)
    {
        if (!target || target == player || !player->CanSeeInWorld(target) || !IsValid(target, player, true, false))
            return false;

        Creature const* creature = target->ToCreature();
        if (creature && creature->IsNeutralToAll())
            return false;

        float const aggroRange = std::min(range, target->GetAttackDistance(player));
        return landing.sqDistance(target) <= aggroRange * aggroRange;
    };
    Unit* hostile = nullptr;
    MaNGOS::UnitSearcher<decltype(canAggro)> searcher(hostile, canAggro);
    Cell::VisitAllObjects(landing.getX(), landing.getY(), player->GetMap(), searcher, range, true);
    return hostile != nullptr;
}

bool PossibleTargetsValue::IsValid(Unit* target, Player* player, bool ignoreLos, bool respectLeash)
{
    // If the target is available
    if (target && target->IsInWorld() && (target->GetMapId() == player->GetMapId()))
    {
        // If the target is dead
        if (sServerFacade.UnitIsDead(target))
        {
            return false;
        }

        // If the target is friendly
        if (IsFriendly(target, player))
        {
            return false;
        }

        // If the target can't be attacked
        if (!IsAttackable(target, player))
        {
            return false;
        }

        // Being in combat with *this* target is a reason to know where it is
        // without seeing it. Being in combat at all is not: player->IsInCombat()
        // used to be part of this, which meant a bot fighting anyone could pick
        // out every stealthed player within range.
        bool isInCombatWithTarget = target->GetVictim() == player || 
                                     target->getThreatManager().getThreat(player) > 0.0f;

        if (!ignoreLos && !isInCombatWithTarget)
        {
            if (!target->IsVisibleForOrDetect(player, player->GetCamera().GetBody(), true))
            {
                return false;
            }
        }
        if (respectLeash && !CanFreeMoveValue::CanFreeAttack(GetBotAI(player), target))
            return false;

        return true;
    }

    return false;
}
