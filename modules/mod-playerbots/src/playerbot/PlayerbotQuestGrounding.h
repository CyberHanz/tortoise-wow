#ifndef _PLAYERBOT_QUESTGROUNDING_H
#define _PLAYERBOT_QUESTGROUNDING_H

#include <string>

class Player;

// Quest grounding for the LLM chat pipeline. Mirrors
// ChatHelper::BuildItemContextBlock() (see PlayerbotChatAI.cpp's "<pre
// prompt>" item-data block) but for quest links: turns a real in-game quest
// link such as [Need for a Cure] into authoritative server quest data --
// title, level, objective summary, requirement names/counts, and (when the
// current speaker is known) their own status/progress on that quest --
// instead of leaving the LLM to guess from the bare title alone.
//
// Kept in its own module-local file rather than added to ChatHelper.cpp or
// PlayerbotAI.cpp: those upstream files need only the single call-site hook
// in PlayerbotChatAI.cpp (see the comment at that call site). This file
// reuses, but does not modify:
//   - ChatHelper::ExtractAllQuestIds() for quest-id extraction from chat text
//   - sObjectMgr.GetQuestTemplate() for the quest template
//   - Quest's own ReqItemId/ReqItemCount/ReqCreatureOrGOId/ReqCreatureOrGOCount
//     objective arrays
//   - Player::GetQuestStatus() / GetQuestStatusData() / GetQuestRewardStatus()
//     for the current speaker's status/progress
//
// No giver/turn-in reverse index here -- deliberately out of scope for this
// pass (a quest link already names the quest; nothing to reverse-look-up).
class PlayerbotQuestGrounding
{
public:
    // Returns a compact "<quest data>...</quest data>" block covering every
    // real quest link (Hquest:<id>[:level]) found in `message` that resolves
    // to a known quest template. Returns "" when the message contains no
    // quest link, or when every quest link in it fails to resolve --
    // unknown/removed quest ids are skipped, never guessed, same rule
    // BuildItemContextBlock() follows for unresolved items.
    //
    // `speaker` is the CURRENT SPEAKER for this chat turn. When non-null,
    // their own quest status and, where the quest is on their log,
    // objective progress counts are appended to each quest's entry. May be
    // null (no resolvable Player for this turn) -- in that case only the
    // static quest data is reported, exactly like the no-speaker branch of
    // the identity-context block above this call site.
    static std::string BuildQuestContextBlock(const std::string& message, Player* speaker);

private:
    // Resolves a Quest's signed ReqCreatureOrGOId[i] (>0 Creature, <0
    // GameObject -- see QuestDef.h) to that creature/gameobject template's
    // name, or "" if the id is 0 or the template is missing (caller skips
    // the requirement entirely rather than reporting a guessed/placeholder
    // name for it).
    // int32 here matches Quest::ReqCreatureOrGOId[i]'s own declared type
    // (QuestDef.h) exactly -- this header is only ever included after
    // playerbot/playerbot.h (see PlayerbotQuestGrounding.cpp and the
    // PlayerbotChatAI.cpp hook), which already brings that typedef in, so
    // no extra include is needed here.
    static std::string GetRequirementName(int32 reqCreatureOrGoId);
};

#endif
