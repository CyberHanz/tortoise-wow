
#include "playerbot/playerbot.h"
#include "DeadValues.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/DeathLoopGuard.h"
#include "playerbot/ResurrectionSickness.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "DBCStores.h"
#include "playerbot/TravelNode.h" // TRAVEL_GRAPH_REPAIR_20261031 (D)
#include "Group/Group.h"

using namespace ai;

// DEATH_RECOVERY_CONSISTENCY_20261115
bool ai::UsesConsistentDeathRecovery(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot->GetMap() || bot->GetMap()->Instanceable() || bot->InBattleGround() ||
        bot->IsHardcore() || !bot->GetSession() ||
        ai->IsRealPlayer() || ai->HasRealPlayerMaster() || ai->HasActivePlayerMaster())
        return false;

    auto roster = bot->GetRouteRoster();
    if (!roster || roster->leader == bot->GetObjectGuid())
        return true;

    HashMapHolder<Player>::ReadGuard guard(HashMapHolder<Player>::GetLock());
    auto const& players = HashMapHolder<Player>::GetContainer();
    auto const leader = players.find(roster->leader);
    return leader == players.end() || !leader->second || !leader->second->GetSession() ||
        !ai->IsRealPlayer(leader->second);
}

bool ai::CorpseRunIsTracked(Player* bot)
{
    return bot && bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) && bot->GetMap() &&
        !bot->GetMap()->Instanceable() && !bot->InBattleGround() && !bot->IsHardcore();
}

bool ai::HasResurrectionSickness(Player* bot)
{
    if (!bot)
        return false;

    if (bot->HasAura(SPELL_ID_PASSIVE_RESURRECTION_SICKNESS))
        return true;

    ChrRacesEntry const* race = sChrRacesStore.LookupEntry(bot->GetRace());
    return race && race->resSicknessSpellId &&
        race->resSicknessSpellId != SPELL_ID_PASSIVE_RESURRECTION_SICKNESS &&
        bot->HasAura(race->resSicknessSpellId);
}

bool ai::ResurrectionSicknessBlocksActivity(Player* bot)
{
    if (!bot)
        return false;

    return resurrection_sickness::ActivityBlocked(bot->IsAlive(),
        bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST), HasResurrectionSickness(bot));
}

bool ai::SicknessAllowsAttack(Player* bot, Unit* target)
{
    if (!bot || !target)
        return false;

    bool const attacksBot = target->GetVictim() == bot || target->GetTarget() == bot;
    return resurrection_sickness::DefensiveTargetAllowed(
        ResurrectionSicknessBlocksActivity(bot), attacksBot);
}

// The active death loop zone (DeathLoopGuard.h) the corpse lies in, if any.
static const DeathZone* GetCorpseDeathZone(PlayerbotAI* ai, Corpse* corpse)
{
    if (!sPlayerbotAIConfig.deathLoop.enabled || !corpse || !UsesConsistentDeathRecovery(ai))
        return nullptr;

    DeathLoopState* deathLoop = ai->GetAiObjectContext()->GetValue<DeathLoopState*>("death loop")->Get();
    return deathLoop->ZoneAt(corpse->GetMapId(), corpse->GetPositionX(), corpse->GetPositionY(),
        time(nullptr), sPlayerbotAIConfig.deathLoop.avoidRadius);
}

// TRAVEL_GRAPH_REPAIR_20261031 (D): graveyard traps. A graveyard whose
// spirit healer stands within RouteSafety.GraveyardTrapRadius of a hostile
// guard of level >= L + GuardMargin revives the bot among those guards (GY57
// Aerie Peak for Horde ghosts from The Hinterlands). For autonomous bots
// without a real player master/leader such a graveyard is never chosen while
// a safe one exists on the map; the ghost walks there (ghosts are not
// attacked). The core repop (release spirit) is not changed, no teleport.
static bool TrapRuleApplies(Player* bot)
{
    return TravelNodeMap::recoveryRouteSafetyContext(bot).active;
}

// GRAVEYARD_SAFETY_FIX_20261115: the healer's position is the point at
// which the ghost interacts. The native handler can instead use the corpse grave.
WorldSafeLocsEntry const* ai::GetSpiritHealerCorpseGrave(Player* bot)
{
    Corpse const* corpse = bot->GetCorpse();
    return corpse ? sObjectMgr.GetClosestGraveYard(corpse->GetPositionX(), corpse->GetPositionY(),
        corpse->GetPositionZ(), corpse->GetMapId(), bot->GetTeam()) : nullptr;
}

WorldPosition ai::GetSpiritHealerLanding(Player* bot, WorldSafeLocsEntry const* corpseGrave,
    WorldPosition const& interaction)
{
    WorldSafeLocsEntry const* dest = sObjectMgr.GetSpiritResurrectionDestination(corpseGrave,
        interaction.getX(), interaction.getY(), interaction.getZ(), interaction.getMapId(), bot->GetTeam());
    return dest ? WorldPosition(dest) : interaction;
}

bool ai::IsUnsafeHealerLanding(Player* bot, WorldPosition const& landing)
{
    return sTravelMgr.IsGraveyardTrap(landing.getMapId(), landing.getX(), landing.getY(),
        bot->GetTeam(), bot->GetLevel(), true);
}

static bool IsTrapGraveyard(Player* bot, WorldSafeLocsEntry const* grave,
    bool assessLanding, WorldSafeLocsEntry const* corpseGrave)
{
    if (assessLanding)
        return IsUnsafeHealerLanding(bot, GetSpiritHealerLanding(bot, corpseGrave, WorldPosition(grave)));
    return sTravelMgr.IsGraveyardTrap(grave->map_id, grave->x, grave->y, bot->GetTeam(), bot->GetLevel());
}

// Nearest graveyard of the bot's team (or neutral) on the map that is no trap;
// level-appropriate areas first, any area after that.
static WorldSafeLocsEntry const* NearestSafeGraveyard(Player* bot, uint32 mapId, float x, float y,
    bool assessLanding, WorldSafeLocsEntry const* corpseGrave)
{
    WorldSafeLocsEntry const* best[2] = { nullptr, nullptr };
    float bestDist[2] = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };

    for (auto mapValues : sWorld.GetGraveyardManager().GetGraveyardMap())
    {
        GraveYardData const& data = mapValues.second;
        if (data.team != bot->GetTeam() && data.team != TEAM_BOTH_ALLOWED)
            continue;
        WorldSafeLocsEntry const* entry = sWorldSafeLocsStore.LookupEntry(data.safeLocId);
        if (!entry || entry->map_id != mapId)
            continue;
        // Only a graveyard with a spirit healer (the ghost must be able to revive there).
        if (!sTravelMgr.HasSpiritHealerNear(entry->map_id, entry->x, entry->y, 60.0f))
            continue;
        if (IsTrapGraveyard(bot, entry, assessLanding, corpseGrave))
            continue;

        uint32 const zoneId = sTerrainMgr.GetZoneId(entry->map_id, entry->x, entry->y, entry->z);
        AreaTableEntry const* area = GetAreaEntryByAreaID(zoneId);
        int const tier = (area && bot->GetLevel() + 5 >= (uint32)area->area_level) ? 0 : 1;
        float const dist = (entry->x - x) * (entry->x - x) + (entry->y - y) * (entry->y - y);
        if (dist < bestDist[tier])
        {
            bestDist[tier] = dist;
            best[tier] = entry;
        }
    }
    return best[0] ? best[0] : best[1];
}

GuidPosition GraveyardValue::Calculate()
{
    WorldPosition refPosition = bot, botPos(bot);

    if (getQualifier() == "master")
    {
        if (ai->GetGroupMaster() && ai->IsSafe(ai->GetGroupMaster()) && ai->GetGroupMaster()->GetMapId() == bot->GetMapId())
        {
            refPosition = ai->GetGroupMaster();
        }
    }
    else if (getQualifier() == "travel")
    {
        auto travelTarget = AI_VALUE(TravelTarget*, "travel target");

        // A cleared travel target is deliberately left at the null position
        // (0,0,0) with NONE/EXPIRED status. Never derive a graveyard from it:
        // doing so can send a dead bot across the world toward a graveyard
        // near the map origin instead of back toward its corpse.
        if (!travelTarget ||
            !travelTarget->GetPosition() ||
            travelTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_NONE ||
            travelTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_EXPIRED ||
            travelTarget->GetPosition()->getMapId() != bot->GetMapId())
        {
            return GuidPosition();
        }

        refPosition = *travelTarget->GetPosition();
    }
    else if (getQualifier() == "another closest appropriate")
    {
        //just get ANOTHER nearest appropriate for level (neutral or same team zone)
        if (auto anotherAppropriate = GetAnotherAppropriateClosestGraveyard())
        {
            return GuidPosition(0, anotherAppropriate);
        }
    }

    WorldSafeLocsEntry const* ClosestGrave = bot->GetMap()->GetGraveyardManager().GetClosestGraveYard(
        refPosition.getX(),
        refPosition.getY(),
        refPosition.getZ(),
        refPosition.getMapId(),
        bot->GetTeam()
    );

    // TRAVEL_GRAPH_REPAIR_20261031 (D)
    bool const assessLanding = sPlayerbotAIConfig.routeSafety.enabled &&
        bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) && UsesConsistentDeathRecovery(ai);
    WorldSafeLocsEntry const* corpseGrave = assessLanding ? GetSpiritHealerCorpseGrave(bot) : nullptr;
    if (ClosestGrave && (assessLanding || TrapRuleApplies(bot)) &&
        IsTrapGraveyard(bot, ClosestGrave, assessLanding, corpseGrave))
    {
        if (WorldSafeLocsEntry const* safe = NearestSafeGraveyard(bot, refPosition.getMapId(),
            refPosition.getX(), refPosition.getY(), assessLanding, corpseGrave))
        {
            TravelNodeMap::noteRouteSafety("graveyard_avoided");
            ClosestGrave = safe;
        }
    }

    if (!ClosestGrave)
    {
        sLog.outDetail(
            "ERROR: Unable to find closest graveyard in GraveyardValue, will return GuidPosition() which is 0,0,0 - bot #%d %s:%d <%s>",
            bot->GetGUIDLow(),
            bot->GetTeam() == ALLIANCE ? "A" : "H",
            bot->GetLevel(),
            bot->GetName()
        );
        return GuidPosition();
    }

    return GuidPosition(0, ClosestGrave);
}

WorldSafeLocsEntry const* GraveyardValue::GetAnotherAppropriateClosestGraveyard() const
{
    // near
    float distNear = std::numeric_limits<float>::max();
    WorldSafeLocsEntry const* entryNear = nullptr;

    // far
    WorldSafeLocsEntry const* entryFar = nullptr;

    Corpse* corpse = bot->GetCorpse();
    if (!corpse || !corpse->IsPositionValid())
        return nullptr;

    bool const assessLanding = sPlayerbotAIConfig.routeSafety.enabled &&
        bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) && UsesConsistentDeathRecovery(ai);
    bool const avoidTraps = assessLanding || TrapRuleApplies(bot);
    WorldSafeLocsEntry const* corpseGrave = assessLanding ? GetSpiritHealerCorpseGrave(bot) : nullptr;

    uint32 botMapId = corpse->GetMapId();
    // Corpses outlive their instance maps; never dereference the old Map here.
    uint32 botZoneId = sTerrainMgr.GetZoneId(botMapId, corpse->GetPositionX(),
        corpse->GetPositionY(), corpse->GetPositionZ());

    for (auto mapValues : sWorld.GetGraveyardManager().GetGraveyardMap())
    {
        uint32 locId = mapValues.first;
        GraveYardData const& graveyardData = mapValues.second;

        //skip non-neutral or hostile graveyards
        if (graveyardData.team != bot->GetTeam() && graveyardData.team != TEAM_BOTH_ALLOWED)
            continue;

        WorldSafeLocsEntry const* graveyardCoreEntry = sWorldSafeLocsStore.LookupEntry(graveyardData.safeLocId);
        if (!graveyardCoreEntry)
            continue;

        //skip different maps (no need for other continents)
        if (graveyardCoreEntry->map_id != botMapId)
            continue;

        if (assessLanding &&
            !sTravelMgr.HasSpiritHealerNear(graveyardCoreEntry->map_id, graveyardCoreEntry->x, graveyardCoreEntry->y, 60.0f))
            continue;
        if (avoidTraps && IsTrapGraveyard(bot, graveyardCoreEntry, assessLanding, corpseGrave))
            continue;

        uint32 graveyardZoneId = sTerrainMgr.GetZoneId(graveyardCoreEntry->map_id, graveyardCoreEntry->x, graveyardCoreEntry->y, graveyardCoreEntry->z);
        auto graveyardAreaEntry = GetAreaEntryByAreaID(graveyardZoneId);

        //skip same zone
        if (graveyardZoneId == botZoneId)
            continue;

        if (!graveyardAreaEntry)
            continue;

        //skip higher level zones
        if (bot->GetLevel() + 5 < (uint32)graveyardAreaEntry->area_level)
            continue;

        float dist = WorldPosition(corpse).sqDistance(graveyardCoreEntry);

        if (dist < distNear)
        {
            distNear = dist;
            entryNear = graveyardCoreEntry;
        }
    }

    if (entryNear)
        return entryNear;

    return entryFar;
}

GuidPosition BestGraveyardValue::Calculate()
{
    Corpse* corpse = bot->GetCorpse();
    if (!corpse)
    {
        sLog.outDetail(
            "ERROR: Unable to find closest graveyard in BestGraveyardValue, will return GuidPosition() which is 0,0,0 - bot #%d %s:%d <%s>",
            bot->GetGUIDLow(),
            bot->GetTeam() == ALLIANCE ? "A" : "H",
            bot->GetLevel(),
            bot->GetName()
        );
        return GuidPosition();
    }

    uint32 deathCount = AI_VALUE(uint32, "death count");

    //attempt to revive at other same map graveyards which are not enemy territory
    //A corpse inside a death loop zone counts as repeated deaths here: "death count" is
    //cleared by XP, the death loop memory is not.
    if (!ai->HasActivePlayerMaster() && (deathCount >= DEATH_COUNT_BEFORE_TRYING_ANOTHER_GRAVEYARD || GetCorpseDeathZone(ai, corpse)))
    {
        GuidPosition anotherGraveyard = AI_VALUE2(GuidPosition, "graveyard", "another closest appropriate");
        if (anotherGraveyard)
        {
            return anotherGraveyard;
        }
        sLog.outDetail(
            "ERROR: Unable to find another closest appropriate graveyard in BestGraveyardValue, resorting to self graveyard - bot #%d %s:%d <%s>",
            bot->GetGUIDLow(),
            bot->GetTeam() == ALLIANCE ? "A" : "H",
            bot->GetLevel(),
            bot->GetName()
        );
    }

    //Revive near master.
    if ((ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) ||
        ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT)) &&
        ai->GetGroupMaster() && ai->GetGroupMaster() != bot)
    {
        GuidPosition masterGraveyard = AI_VALUE2(GuidPosition, "graveyard", "master");
        if (masterGraveyard)
        {
            return masterGraveyard;
        }
        sLog.outDetail(
            "ERROR: Unable to find master graveyard in BestGraveyardValue, resorting to self graveyard - bot #%d %s:%d <%s>",
            bot->GetGUIDLow(),
            bot->GetTeam() == ALLIANCE ? "A" : "H",
            bot->GetLevel(),
            bot->GetName()
        );
    }

    // Only let the travel target influence resurrection after repeated deaths.
    // On an ordinary corpse run, selecting a graveyard near a distant travel
    // target can make the ghost try to cross mountains/zones instead of
    // returning to its nearby corpse.
    if (deathCount >= DEATH_COUNT_BEFORE_TRYING_ANOTHER_GRAVEYARD &&
        AI_VALUE2(GuidPosition, "graveyard", "travel") &&
        AI_VALUE2(GuidPosition, "graveyard", "travel").fDist(corpse) > sPlayerbotAIConfig.reactDistance)
    {
        GuidPosition travelGraveyard = AI_VALUE2(GuidPosition, "graveyard", "travel");
        if (travelGraveyard)
        {
            return travelGraveyard;
        }
        sLog.outDetail(
            "ERROR: Unable to find travel graveyard in BestGraveyardValue, resorting to self graveyard - bot #%d %s:%d <%s>",
            bot->GetGUIDLow(),
            bot->GetTeam() == ALLIANCE ? "A" : "H",
            bot->GetLevel(),
            bot->GetName()
        );
    }

    return AI_VALUE2(GuidPosition, "graveyard", "self");
}

bool ShouldSpiritHealerValue::Calculate()
{
    // TRAVEL_LIFECYCLE_20261122: a ghost flag/recovery latch is not death.
    if (bot->IsAlive())
        return false;
    // RECOVERY_DESTINATION_LATCH_20261121: corpse first. Durability, an
    // existing sickness aura, the global death count and ghost time used to
    // become true during a successful corpse walk. The fallback then sent the
    // ghost back, which is the loop between corpse and spirit healer.
    if (!bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))
        return false;

    if (bot->InBattleGround() || bot->IsHardcore())
        return false;

    Corpse* corpse = bot->GetCorpse();
    // A corpse inside an instance stays on the portal / corpse run. A missing
    // corpse is the justified healer fallback. Path failure does not qualify.
    if (bot->GetMap() && bot->GetMap()->Instanceable())
        return corpse == nullptr;

    if (!corpse)
        return true;

    DeathLoopState* deathLoop = AI_VALUE(DeathLoopState*, "death loop");
    if (deathLoop->MatchesRecovery(corpse->GetGUIDLow(), corpse->GetGhostTime()))
    {
        if (deathLoop->IsSpiritHealerCommitted() || deathLoop->NeedsHealerAfterCorpseFailure())
            return true;
        if (deathLoop->IsCorpseFallbackActive())
            return false;
    }

    // Death loop guard. Only when the corpse run is known to be unsafe:
    // FindCorpseAction found hostiles at the corpse after the normal wait
    // (committed, so the choice does not flip while the ghost walks), or the
    // bot kept dying in the zone after it was created. A corpse in a zone
    // alone is not a reason: a safe corpse run stays the corpse run.
    if (const DeathZone* zone = GetCorpseDeathZone(ai, corpse))
    {
        if (deathLoop->IsSpiritHealerCommitted())
            return true;

        if (sPlayerbotAIConfig.deathLoop.escalateDeaths && zone->deaths >= sPlayerbotAIConfig.deathLoop.escalateDeaths)
            return true;
    }

    // DEATH_LOOP_CORPSE_GIVEUP_20261030 (DeathLoopGuard.h ShouldGiveUpCorpseRun):
    // an autonomous bot that died DeathLoop.CorpseGiveUpDeaths times at this
    // spot takes the spirit healer instead of reviving at the corpse again.
    if (sPlayerbotAIConfig.deathLoop.enabled && sPlayerbotAIConfig.deathLoop.corpseGiveUpDeaths && bot->GetSession())
    {
        if (ShouldGiveUpCorpseRun(UsesConsistentDeathRecovery(ai), ai->HasActivePlayerMaster(),
                deathLoop->GetSpotDeaths(), sPlayerbotAIConfig.deathLoop))
            return true;
    }

    return false;
}
