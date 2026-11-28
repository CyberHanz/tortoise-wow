
#include "playerbot/playerbot.h"
#include "PartyMemberValue.h"
#include "playerbot/PartySearchDiag.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "FreeMoveValues.h"
#include "LastMovementValue.h"
#include <cinttypes>
#include <cstdio>

using namespace ai;

namespace ai::party_search_diag
{
Scope::Scope(Player const& bot, char const* label)
{
    current = nullptr;
    if (!enabled.load(std::memory_order_relaxed) || !BgAi::Current())
        return;

    // Private PRNG: do not perturb any gameplay draws or sample on bot GUID.
    static thread_local uint32_t sequence = static_cast<uint32_t>(BgAi::SteadyNs());
    sequence = sequence * 1664525u + 1013904223u;
    if (sequence >> 24)
        return;

    sample = {};
    value = label;
    map = bot.GetMapId();
    instance = bot.GetInstanceId();
    wallStart = BgAi::SteadyNs();
    sample.cpuOk = BgAi::ThreadCpuNs(cpuStart);
    current = &sample;
}

Scope::~Scope()
{
    current = previous;
    if (!value)
        return;

    uint64_t const wallNs = BgAi::SteadyNs() - wallStart;
    uint64_t cpuEnd;
    bool const cpuOk = sample.cpuOk && BgAi::ThreadCpuNs(cpuEnd);
    char line[1536];
    int size = std::snprintf(line, sizeof(line),
        "PARTY_SEARCH_DIAG value=%s map=%" PRIu32 " inst=%" PRIu32 " sample_every=256 cpu_ok=%d"
        " wall_ns=%" PRIu64 " cpu_ns=%" PRIu64 " grouped=%d"
        " group_refs=%" PRIu64 " group_guids=%" PRIu64 " nearby_guids=%" PRIu64 " nearby_used=%" PRIu64
        " candidate_guids=%" PRIu64 " classified=%" PRIu64 " player_checks=%" PRIu64 " pet_checks=%" PRIu64
        " rpg_checks=%" PRIu64 " talent_under10=%" PRIu64 " aura_holders=%" PRIu64 " dispel_holders=%" PRIu64,
        value, map, instance, cpuOk, wallNs, cpuOk ? cpuEnd - cpuStart : uint64_t{0}, sample.grouped,
        sample.groupRefs, sample.groupGuids, sample.nearbyGuids, sample.nearbyUsed,
        sample.candidateGuids, sample.classified, sample.playerChecks, sample.petChecks,
        sample.rpgChecks, sample.talentUnder10, sample.auraHolders, sample.dispelHolders);

    static constexpr char const* phases[] = {
        "group", "nearby", "nearby_scan", "classify", "heal", "tank", "contains", "engine_contains",
        "talent", "predicate", "aura", "dispel"
    };
    static_assert(sizeof(phases) / sizeof(phases[0]) == PhaseCount);
    for (unsigned i = 0; i < PhaseCount && size > 0 && size < int(sizeof(line)); ++i)
        size += std::snprintf(line + size, sizeof(line) - size, " %s_n=%" PRIu64 " %s_cpu_ns=%" PRIu64,
            phases[i], sample.timings[i].calls, phases[i], cpuOk ? sample.timings[i].cpuNs : uint64_t{0});

    if (size > 0 && size < int(sizeof(line)))
        Log::Instance().out(LOG_PERFORMANCE, "%s", line);
}
}

namespace
{
bool CheckPartyPredicate(FindPlayerPredicate& predicate, Unit* target,
                         uint64_t party_search_diag::Sample::* counter)
{
    if (auto* sample = party_search_diag::current)
        ++(sample->*counter);
    party_search_diag::Timer timing(party_search_diag::Predicate);
    return predicate.Check(target);
}
}

Unit* PartyMemberValue::FindPartyMember(std::list<Player*>* party, FindPlayerPredicate &predicate, bool ignoreTanks)
{
    for (std::list<Player*>::iterator i = party->begin(); i != party->end(); ++i)
    {
        Player* player = *i;

        if (!player)
            continue;

        // SAME MAP ONLY, and check it first. Everything below reads the other
        // bot's AI - IsTank and the predicates go through
        // Engine::ContainsStrategy - which is only safe while that bot is
        // updated on the map thread we are running on. A member that has left
        // the instance (strays end up out in Elwynn) is updated by a different
        // thread, and the read then races its own ChangeStrategy, tearing the
        // strategy map apart: SIGABRT in NextAction::clone, and in
        // _Rb_tree_rebalance_for_erase.
        //
        // It is the right answer on its own terms too - there is no healing or
        // assisting across map boundaries, so such a member cannot be the
        // answer to any party question anyway.
        if (!player->FindMap() || player->FindMap() != bot->FindMap())
            continue;

        if (ignoreTanks && ai->IsTank(player))
            continue;

        if (bot->GetGroup() && !player->IsInGroup(bot) && !CanFreeMoveValue::CanFreeMoveTo(ai, player))
            continue;

        if (Check(player) && CheckPartyPredicate(predicate, player, &party_search_diag::Sample::playerChecks))
            return player;

        Pet* pet = player->GetPet();
        if (pet && Check(pet) && CheckPartyPredicate(predicate, pet, &party_search_diag::Sample::petChecks))
            return pet;
    }

    return NULL;
}

Unit* PartyMemberValue::FindPartyMember(FindPlayerPredicate &predicate, bool ignoreOutOfGroup, bool ignoreTanks)
{
    auto* const sample = party_search_diag::current;
    Player* master = GetMaster();

    std::list<ObjectGuid> nearestPlayers;

    Group* group = bot->GetGroup();
    if (group)
    {
        party_search_diag::Timer groupTiming(party_search_diag::Group);
        if (sample)
            sample->grouped = true;
        for (GroupReference *ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            if (sample)
                ++sample->groupRefs;
            if (!ref->getSource() || bot->GetMapId() != ref->getSource()->GetMapId()) continue;

            if (ref->getSource() != bot)
            {
                if (ref->getSubGroup() != bot->GetSubGroup())
                {
                    nearestPlayers.push_back(ref->getSource()->GetObjectGuid());
                }
                else
                {
                    nearestPlayers.push_front(ref->getSource()->GetObjectGuid());
                }
            }
        }
        if (sample)
            sample->groupGuids += nearestPlayers.size();
    }
    
    bool allowBufOutOfGroupPlayers = !ignoreOutOfGroup;

    if (allowBufOutOfGroupPlayers && !ai->AllowActivity(OUT_OF_PARTY_ACTIVITY))
        allowBufOutOfGroupPlayers = false;

    if (allowBufOutOfGroupPlayers && AI_VALUE2(float, "distance", "master target") > sPlayerbotAIConfig.sightDistance)
        allowBufOutOfGroupPlayers = false;

    if (allowBufOutOfGroupPlayers && AI_VALUE2(uint32, "current mount speed", "self target"))
        allowBufOutOfGroupPlayers = false;

    if (allowBufOutOfGroupPlayers && !AI_VALUE(LastMovement&, "last movement").lastPath.empty() && AI_VALUE(LastMovement&, "last movement").lastPath.getBack().distance(bot) > sPlayerbotAIConfig.sightDistance)
        allowBufOutOfGroupPlayers = false;

    if (allowBufOutOfGroupPlayers)
    {
        party_search_diag::Timer nearbyTiming(party_search_diag::Nearby);
        std::list<ObjectGuid> nearestOutOfGroupPlayers;
        if (ai->AllowActivity(OUT_OF_PARTY_ACTIVITY))
            nearestOutOfGroupPlayers = AI_VALUE(std::list<ObjectGuid>, "nearest friendly players");

        if (sample)
            sample->nearbyGuids += nearestOutOfGroupPlayers.size();
        if (nearestOutOfGroupPlayers.size() < 100)
        {
            if (sample)
                sample->nearbyUsed += nearestOutOfGroupPlayers.size();
            nearestPlayers.splice(nearestPlayers.end(), nearestOutOfGroupPlayers);
        }
    }

    std::list<Player*> healers, tanks, others, masters;
    if (master) masters.push_back(master);
    party_search_diag::Timer classifyTiming(party_search_diag::Classify);
    if (sample)
        sample->candidateGuids += nearestPlayers.size();
    for (std::list<ObjectGuid>::iterator i = nearestPlayers.begin(); i != nearestPlayers.end(); ++i)
    {
        Player* player = dynamic_cast<Player*>(ai->GetUnit(*i));
        if (!player || player == bot) 
        {
            continue;
        }

        // PARTY_ROLE_DEDUP_OPT_20261111: resolve exact map ownership before
        // reading another bot's strategies. Keep the later check at selection.
        Map const* candidateMap = player->FindMap();
        if (!candidateMap || candidateMap != bot->FindMap())
            continue;

        if (sample)
            ++sample->classified;
        StrategyType const role = ai->GetPartyMemberRole(player, ignoreTanks);
        if (role == STRATEGY_TYPE_HEAL)
        {
            healers.push_back(player);
        }
        else if (role == STRATEGY_TYPE_TANK)
        {
            tanks.push_back(player);
        }
        else if (player != master)
        {
            others.push_back(player);
        }
    }
    classifyTiming.Stop();

    for (auto* party : { &healers, &tanks, &masters, &others })
    {
        Unit* target = FindPartyMember(party, predicate, ignoreTanks);
        if (target)
            return target;
    }

    if (allowBufOutOfGroupPlayers)
    {
        if (GuidPosition rpgTarget = AI_VALUE(GuidPosition, "rpg target"))
        {
            Unit* target = rpgTarget.GetCreature(bot->GetInstanceId());

            if (target && sServerFacade.IsFriendlyTo(bot, target) &&
                CheckPartyPredicate(predicate, target, &party_search_diag::Sample::rpgChecks) &&
                CanFreeMoveValue::CanFreeMoveTo(ai, target))
                return target;
        }
    }

    return NULL;
}

bool PartyMemberValue::Check(Unit* player)
{
    return player && player != bot && player->GetMapId() == bot->GetMapId() &&
        bot->IsWithinDistInMap(player, sPlayerbotAIConfig.sightDistance, false);
}

bool PartyMemberValue::IsTargetOfSpellCast(Player* target, SpellEntryPredicate &predicate)
{
    std::list<ObjectGuid> nearestPlayers = AI_VALUE(std::list<ObjectGuid>, "nearest friendly players");
    ObjectGuid targetGuid = target ? target->GetObjectGuid() : bot->GetObjectGuid();
    ObjectGuid corpseGuid = target && target->GetCorpse() ? target->GetCorpse()->GetObjectGuid() : ObjectGuid();

    for (std::list<ObjectGuid>::iterator i = nearestPlayers.begin(); i != nearestPlayers.end(); ++i)
    {
        Player* player = dynamic_cast<Player*>(ai->GetUnit(*i));
        if (!player || player == bot)
            continue;

        if (player->IsNonMeleeSpellCasted(true))
        {
            for (int type = CURRENT_GENERIC_SPELL; type < CURRENT_MAX_SPELL; type++) 
            {
                Spell* spell = player->GetCurrentSpell((CurrentSpellTypes)type);
                if (spell && predicate.Check(spell->m_spellInfo)) 
                {
                    ObjectGuid unitTarget = spell->m_targets.getUnitTargetGuid();
                    if (unitTarget == targetGuid)
                        return true;

                    if (corpseGuid)
                    {
                        ObjectGuid corpseTarget = spell->m_targets.getCorpseTargetGuid();
                        if (corpseTarget == corpseGuid)
                            return true;
                    }
                }
            }
        }
    }

    return false;
}
