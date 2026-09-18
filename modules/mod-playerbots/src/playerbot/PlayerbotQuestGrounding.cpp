#include "playerbot/playerbot.h"
#include "PlayerbotQuestGrounding.h"

#include <set>
#include <sstream>

// Same reasoning as ChatHelper::BuildItemContextBlock()'s maxItems=5: keep
// the block small. Quest entries are heavier per-entry than item entries
// (title+level+objective+requirements+status vs. one line), so this caps
// lower.
static const size_t MAX_QUESTS_IN_BLOCK = 3;

// Objective text (Quest::GetObjectives()) is free-form quest-log prose and
// can run long; truncate rather than dumping the whole thing into every
// prompt, per "do not dump huge quest text unless needed."
static const size_t MAX_OBJECTIVE_CHARS = 220;

std::string PlayerbotQuestGrounding::GetRequirementName(int32 reqCreatureOrGoId)
{
    if (!reqCreatureOrGoId)
        return std::string();

    // Quest.h: ">0 Creature <0 Gameobject".
    if (reqCreatureOrGoId < 0)
    {
        GameObjectInfo const* info = sObjectMgr.GetGameObjectInfo(uint32(-reqCreatureOrGoId));
        return info ? std::string(info->name) : std::string();
    }

    CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(uint32(reqCreatureOrGoId));
    return info ? std::string(info->name) : std::string();
}

std::string PlayerbotQuestGrounding::BuildQuestContextBlock(const std::string& message, Player* speaker)
{
    std::set<uint32> questIds = ChatHelper::ExtractAllQuestIds(message);
    if (questIds.empty())
        return "";

    std::ostringstream out;
    out << "<quest data>\n";
    size_t resolvedCount = 0;

    for (uint32 questId : questIds)
    {
        if (resolvedCount >= MAX_QUESTS_IN_BLOCK)
            break;

        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        if (!quest)
            continue; // unknown/removed quest id -- nothing authoritative to report, skip rather than guess.

        ++resolvedCount;

        out << "- id=" << quest->GetQuestId() << " title=\"" << quest->GetTitle() << "\""
            << " level=" << quest->GetQuestLevel() << "\n";

        std::string const& objectives = quest->GetObjectives();
        if (!objectives.empty())
        {
            bool truncated = objectives.size() > MAX_OBJECTIVE_CHARS;
            out << "  objective: " << objectives.substr(0, MAX_OBJECTIVE_CHARS)
                << (truncated ? "...\n" : "\n");
        }

        // Only a non-null pointer here means the quest is actually on the
        // speaker's log (Player::GetQuestStatusData() looks it up in
        // mQuestStatus without inserting -- see Player.cpp -- so this never
        // creates a bogus in-progress entry for a quest they never picked
        // up, just to read it).
        QuestStatusData const* speakerStatus = speaker ? speaker->GetQuestStatusData(questId) : nullptr;

        // Named requiresLine, not `requires` -- that identifier is a
        // reserved keyword under C++20 (module/concept requires-clauses);
        // avoiding it here keeps this file safe under any -std= the rest of
        // the tree is built with, now or later.
        std::string requiresLine;
        for (int i = 0; i < QUEST_OBJECTIVES_COUNT; ++i)
        {
            if (quest->ReqItemId[i])
            {
                ItemPrototype const* proto = sObjectMgr.GetItemPrototype(quest->ReqItemId[i]);
                if (proto) // unresolved item id -- skip rather than guess a name.
                {
                    if (!requiresLine.empty())
                        requiresLine += "; ";
                    requiresLine += std::string(proto->Name1) + " x" + std::to_string(quest->ReqItemCount[i]);
                    if (speakerStatus)
                        requiresLine += " (" + std::to_string(speakerStatus->m_itemcount[i]) + "/" + std::to_string(quest->ReqItemCount[i]) + ")";
                }
            }

            if (quest->ReqCreatureOrGOId[i])
            {
                std::string name = GetRequirementName(quest->ReqCreatureOrGOId[i]);
                if (!name.empty()) // unresolved creature/GO template -- skip rather than guess a name.
                {
                    if (!requiresLine.empty())
                        requiresLine += "; ";
                    requiresLine += name + " x" + std::to_string(quest->ReqCreatureOrGOCount[i]);
                    if (speakerStatus)
                        requiresLine += " (" + std::to_string(speakerStatus->m_creatureOrGOcount[i]) + "/" + std::to_string(quest->ReqCreatureOrGOCount[i]) + ")";
                }
            }
        }
        if (!requiresLine.empty())
            out << "  requires: " << requiresLine << "\n";

        if (speaker)
        {
            // GetQuestStatus() itself already returns QUEST_STATUS_NONE for
            // a quest not in the speaker's log (Player.cpp), i.e. exactly
            // the "not available" case -- reported explicitly below instead
            // of silently omitting the line, since "the speaker has not
            // picked this quest up" is itself authoritative information the
            // model should not have to guess at.
            QuestStatus status = speaker->GetQuestStatus(questId);
            out << "  speaker_status=" << (status == QUEST_STATUS_NONE ? "NOT_ON_LOG" : QuestStatusToString(status));
            if (status != QUEST_STATUS_NONE && speaker->GetQuestRewardStatus(questId))
                out << " (already turned in)";
            out << "\n";
        }
    }

    if (!resolvedCount)
        return ""; // every quest link failed to resolve -- nothing authoritative to add.

    out << "</quest data>";
    return out.str();
}
