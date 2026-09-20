#include "playerbot/playerbot.h"
#include "ComeToSpeakerChecks.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/WorldPosition.h"
#include "ObjectAccessor.h"

using namespace ai;

Player* ComeToSpeakerChecks::ResolveSpeaker(uint64 speakerGuid)
{
    return sObjectAccessor.FindPlayer(ObjectGuid(speakerGuid));
}

ComeToSpeakerChecks::Verdict ComeToSpeakerChecks::Evaluate(Player* bot, Player* speaker)
{
    if (!sServerFacade.IsAlive(speaker) || speaker->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))
        return Verdict::SpeakerDeadOrGhost;

    WorldPosition speakerPos(speaker);

    // Generic, non-hardcoded faction/area gate -- no city list. Home
    // territory of the faction opposing the BOT's own team is refused;
    // contested/neutral zones (AREATEAM_NONE) are never caught by this, so
    // cross-faction interaction there is left to whatever the server itself
    // already allows.
    if (speakerPos.isEnemyHomeZoneFor(bot->GetTeam()))
        return Verdict::EnemyTerritory;

    const MapEntry* mapEntry = speakerPos.getMapEntry();

    if (mapEntry && mapEntry->IsBattleGround())
        return Verdict::BattlegroundOrArena;

    if (mapEntry && (mapEntry->IsDungeon() || mapEntry->IsRaid()))
    {
        // v1 scope (Hans, 2026-09-19): only "already in the same instance as
        // the speaker" is allowed. No bind/lockout/new-instance-entry logic
        // here -- a bot that would need to enter a fresh instance to reach
        // the speaker is simply refused, not routed through a real entry
        // attempt.
        bool sameInstance = bot->GetMapId() == speaker->GetMapId() && bot->GetInstanceId() == speaker->GetInstanceId();
        if (!sameInstance)
            return Verdict::DifferentInstance;
    }

    return Verdict::Allowed;
}

std::string ComeToSpeakerChecks::ReasonText(Verdict verdict)
{
    switch (verdict)
    {
        case Verdict::SpeakerDeadOrGhost:  return "Ik kom niet, je bent dood of een geest.";
        case Verdict::EnemyTerritory:      return "Ik kan daar niet komen, dat is vijandelijk gebied.";
        case Verdict::BattlegroundOrArena: return "Ik kan niet naar een slagveld of arena komen.";
        case Verdict::DifferentInstance:   return "Ik kan die instance niet binnen.";
        default:                           return std::string();
    }
}
