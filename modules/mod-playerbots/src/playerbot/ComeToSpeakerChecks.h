#pragma once

#include <string>

class Player;

namespace ai
{
    // Every "may this bot still travel to this speaker right now" gate for
    // the "kom naar mij toe" command that depends on the SPEAKER's current
    // state or position: dead/ghost, faction/area, battleground/arena,
    // instance membership.
    //
    // Deliberately excludes:
    //  - command-age timeout and arrival distance -- ComeToPlayerAction.cpp
    //    (strategy/actions/) owns those, since they are about the command's
    //    own bookkeeping, not the destination;
    //  - the addressing-scope decision (who this chat message is actually
    //    addressed to) -- ComeToSpeakerCommand.cpp owns that, since it only
    //    matters once, at command-acceptance time.
    namespace ComeToSpeakerChecks
    {
        enum class Verdict
        {
            Allowed,
            SpeakerDeadOrGhost,
            EnemyTerritory,
            BattlegroundOrArena,
            DifferentInstance
        };

        // Resolves the live Player* for a stored raw ObjectGuid. Returns
        // nullptr if offline/logged out -- callers treat that as "clear the
        // command" directly, never as one of the Verdict values below
        // (those all assume an online speaker).
        Player* ResolveSpeaker(uint64 speakerGuid);

        // `bot` and `speaker` are both known-online Player* here.
        Verdict Evaluate(Player* bot, Player* speaker);

        // Player-facing (Dutch) explanation for a refusal verdict. Empty
        // string for Allowed.
        std::string ReasonText(Verdict verdict);
    }
}
