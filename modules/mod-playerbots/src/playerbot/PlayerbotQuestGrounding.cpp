#include "playerbot/playerbot.h"
#include "PlayerbotQuestGrounding.h"
#include "playerbot/strategy/values/QuestValues.h" // ai::QuestObjectMgr -- reused, not duplicated; see CollectQuestRelationNames() below.
#include "Maps/Map.h" // AreaEntry -- same zone-name lookup mod-playerbots' own WorldPosition.cpp already uses.
#include "playerbot/WorldPosition.h" // ai::WorldPosition::getAreaName() -- same real-spawn zone-name convention PlayerbotChatAI.cpp's own "<... zone>" placeholder already uses (2026-09-19 NPC-location addition, see GetCreatureSpawnZones()/GetGameObjectSpawnZones() below).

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

// Same "keep the block small" reasoning as the two caps above -- a widely
// offered low-level quest (e.g. one handed out by several stationed guards)
// can have many valid questgiver/turn-in entries in core data.
static const size_t MAX_RELATION_NAMES = 3;

// Joins up to MAX_RELATION_NAMES quoted names with "; ", or reports
// `emptyLabel` for an empty list -- see CollectQuestRelationNames() and the
// class comment in the header for what feeds this. Never picks a single
// name out of several: a quest with multiple valid entries shows all of
// them (capped), not just the first one found. `emptyLabel` defaults to
// "unknown" (questgiver/turn-in: core has relation tables for this but no
// entry resolved, so an empty result there is ambiguous); the 2026-09-19
// prerequisite/follow-up callers pass "none" instead, since an empty result
// there is a confirmed fact (core recorded no such quest), not missing data.
static std::string FormatRelationNames(std::vector<std::string> const& names, std::string const& emptyLabel = "unknown")
{
    if (names.empty())
        return emptyLabel;

    size_t shown = names.size() < MAX_RELATION_NAMES ? names.size() : MAX_RELATION_NAMES;

    std::string joined;
    for (size_t i = 0; i < shown; ++i)
    {
        if (i)
            joined += "; ";
        joined += "\"" + names[i] + "\"";
    }

    if (names.size() > shown)
        joined += " (+" + std::to_string(names.size() - shown) + " more)";

    return joined;
}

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

// Real spawn locations for a creature_template entry (2026-09-19
// NPC-location-grounding addition). Live bug this fixes: a free-text
// question about a quest-NPC ("waar is Regthar Deathgate?", asked about a
// questgiver/turn-in/objective creature already named in the same quest
// link's grounding block) had no authoritative location to ground on, so
// the LLM filled the gap with invented/TBC-era zone names. This reverse-
// scans ObjectMgr's own creature SPAWN table (CreatureData -- actual
// placed instances in the world, loaded from the DB "creature" table),
// never the creature_template's own quest-agnostic ZoneOrSort hint
// GetQuestZoneName() above reads for the quest itself. A spawn point can
// list more than one possible creature_id (Penqle's per-spawn random-id
// support); every slot is checked, not just the first. Never guesses: a
// template with zero recorded static spawns (e.g. script/GM-spawned only,
// or removed content) yields an empty list here -- FormatSpawnLocationSuffix()
// below reports that explicitly as "location unknown", never silently
// omitted. No pathfinding: this only reads static spawn coordinates
// already loaded at world start and resolves them to an area name via
// WorldPosition::getAreaName() -- no path is computed. Only run for the
// small, capped set of NPCs a quest link's own grounding block already
// names (questgiver/turn-in/objective), same "chat-triggered, not
// tick-triggered" cost profile CollectQuestRelationNames()'s own full-map
// reverse scan below already relies on -- not a hot path.
static std::vector<std::string> GetCreatureSpawnZones(uint32 creatureEntry)
{
    std::vector<std::string> zones;
    std::set<std::string> seen;

    for (auto const& dataPair : sObjectMgr.GetAllCreatureData())
    {
        bool matches = false;
        for (uint32 id : dataPair.second.creature_id)
        {
            if (id == creatureEntry)
            {
                matches = true;
                break;
            }
        }
        if (!matches)
            continue;

        ai::WorldPosition pos(&dataPair);
        std::string zone = pos.getAreaName();
        if (!zone.empty() && seen.insert(zone).second)
            zones.push_back(zone);
    }

    return zones;
}

// Mirror of GetCreatureSpawnZones() above for gameobject_template entries
// (turn-in/questgiver objects, or an objective GO target). ObjectMgr has no
// public full-map getter for its GameObjectDataMap (unlike
// GetAllCreatureData() above) -- only the templated DoGOData() visitor --
// so a small never-stop-early collector is used here instead, same
// "reuse, don't duplicate ObjectMgr's own storage" rule this file follows
// elsewhere (see CollectQuestRelationNames()'s own ai::QuestObjectMgr use).
static std::vector<std::string> GetGameObjectSpawnZones(uint32 goEntry)
{
    std::vector<std::string> zones;
    std::set<std::string> seen;

    auto collector = [&zones, &seen, goEntry](GameObjectDataPair const& dataPair) -> bool
    {
        if (dataPair.second.id == goEntry)
        {
            ai::WorldPosition pos(&dataPair);
            std::string zone = pos.getAreaName();
            if (!zone.empty() && seen.insert(zone).second)
                zones.push_back(zone);
        }
        return false; // never stop early -- visit every spawn, not just the first match.
    };

    sObjectMgr.DoGOData(collector);
    return zones;
}

// Renders a GetCreatureSpawnZones()/GetGameObjectSpawnZones() result as a
// short parenthetical suffix to append to an already-quoted NPC/object
// name -- " (near Zone1; Zone2)". Deliberately not FormatRelationNames()
// above: that quotes each entry for use as a standalone field value, which
// would double-quote here since the caller already wraps the whole name in
// quotes. Capped at MAX_RELATION_NAMES, same "+N more" convention as
// FormatRelationNames(), for the same reason (a widely-spawned entry can
// have many distinct spawn zones; show all of them, capped, never just
// one). An empty list reports " (location unknown)" -- explicit and never
// silently omitted, since zero recorded static spawns is genuinely
// ambiguous data (script/GM-spawned, or content this fork hasn't loaded),
// not a confirmed "nowhere" fact.
static std::string FormatSpawnLocationSuffix(std::vector<std::string> const& zones)
{
    if (zones.empty())
        return " (location unknown)";

    size_t shown = zones.size() < MAX_RELATION_NAMES ? zones.size() : MAX_RELATION_NAMES;

    std::string joined;
    for (size_t i = 0; i < shown; ++i)
    {
        if (i)
            joined += "; ";
        joined += zones[i];
    }

    if (zones.size() > shown)
        joined += " (+" + std::to_string(zones.size() - shown) + " more)";

    return " (near " + joined + ")";
}

void PlayerbotQuestGrounding::CollectQuestRelationNames(uint32 questId, bool involvedRelation, std::vector<std::string>& outNames)
{
    // ObjectMgr's creature/GO quest-relation maps are indexed entry->questId
    // (a std::multimap), not questId->entry, and only the creature-questgiver
    // one (GetCreatureQuestRelationsMap()) is exposed as a full map on
    // ObjectMgr itself; the other three are entry-keyed bounds lookups only,
    // useless for a reverse (by quest id) search. ai::QuestObjectMgr
    // (strategy/values/QuestValues.h) is mod-playerbots' own existing
    // private-inheritance accessor for reading all four as full maps --
    // already relied on by EntryQuestRelationMapValue::Calculate()
    // (QuestValues.cpp) for this exact reason -- reused here rather than
    // duplicated. No core changes.
    ai::QuestObjectMgr* questObjectMgr = (ai::QuestObjectMgr*)&sObjectMgr;

    QuestRelationsMap& creatureRelations = involvedRelation
        ? questObjectMgr->GetCreatureQuestInvolvedRelationsMap()
        : sObjectMgr.GetCreatureQuestRelationsMap();

    for (auto const& relation : creatureRelations)
    {
        if (relation.second != questId)
            continue;

        CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(relation.first);
        if (info) // unresolved template entry -- skip rather than guess a name.
            outNames.push_back(std::string(info->name) + FormatSpawnLocationSuffix(GetCreatureSpawnZones(relation.first)));
    }

    QuestRelationsMap& goRelations = involvedRelation
        ? questObjectMgr->GetGOQuestInvolvedRelationsMap()
        : questObjectMgr->GetGOQuestRelationsMap();

    for (auto const& relation : goRelations)
    {
        if (relation.second != questId)
            continue;

        GameObjectInfo const* info = sObjectMgr.GetGameObjectInfo(relation.first);
        if (info) // unresolved template entry -- skip rather than guess a name.
            outNames.push_back(std::string(info->name) + " (object)" + FormatSpawnLocationSuffix(GetGameObjectSpawnZones(relation.first)));
    }
}

// A quest "sort" (SharedDefines.h's QuestSort enum) is a category --
// profession, class, faction dailies, a seasonal event -- not a place.
// Labels here are a purely mechanical rendering of the enum's OWN names
// (strip the "QUEST_SORT_" prefix and a trailing "_OLD" version marker,
// replace underscores with spaces, title-case each word) -- never an
// editorial description, since the enum identifier IS the id's
// authoritative meaning. A sort id the enum does not name (e.g. one added
// to game data this core hasn't captured) falls back to the raw numeric
// id, same convention as ChatHelper.cpp's GetItemClassContextName().
static std::string GetQuestSortContextName(int32 sortId)
{
    switch (sortId)
    {
    case QUEST_SORT_EPIC: return "Epic";
    case QUEST_SORT_WAILING_CAVERNS_OLD: return "Wailing Caverns";
    case QUEST_SORT_SEASONAL: return "Seasonal";
    case QUEST_SORT_UNDERCITY_OLD: return "Undercity";
    case QUEST_SORT_HERBALISM: return "Herbalism";
    case QUEST_SORT_SCARLET_MONASTERY_OLD: return "Scarlet Monastery";
    case QUEST_SORT_ULDAMN_OLD: return "Uldamn";
    case QUEST_SORT_WARLOCK: return "Warlock";
    case QUEST_SORT_WARRIOR: return "Warrior";
    case QUEST_SORT_SHAMAN: return "Shaman";
    case QUEST_SORT_FISHING: return "Fishing";
    case QUEST_SORT_BLACKSMITHING: return "Blacksmithing";
    case QUEST_SORT_PALADIN: return "Paladin";
    case QUEST_SORT_MAGE: return "Mage";
    case QUEST_SORT_ROGUE: return "Rogue";
    case QUEST_SORT_ALCHEMY: return "Alchemy";
    case QUEST_SORT_LEATHERWORKING: return "Leatherworking";
    case QUEST_SORT_ENGINEERING: return "Engineering";
    case QUEST_SORT_TREASURE_MAP: return "Treasure Map";
    case QUEST_SORT_SUNKEN_TEMPLE_OLD: return "Sunken Temple";
    case QUEST_SORT_HUNTER: return "Hunter";
    case QUEST_SORT_PRIEST: return "Priest";
    case QUEST_SORT_DRUID: return "Druid";
    case QUEST_SORT_TAILORING: return "Tailoring";
    case QUEST_SORT_SPECIAL: return "Special";
    case QUEST_SORT_COOKING: return "Cooking";
    case QUEST_SORT_FIRST_AID: return "First Aid";
    case QUEST_SORT_LEGENDARY: return "Legendary";
    case QUEST_SORT_DARKMOON_FAIRE: return "Darkmoon Faire";
    case QUEST_SORT_AHN_QIRAJ_WAR: return "Ahn Qiraj War";
    case QUEST_SORT_LUNAR_FESTIVAL: return "Lunar Festival";
    case QUEST_SORT_REPUTATION: return "Reputation";
    case QUEST_SORT_INVASION: return "Invasion";
    case QUEST_SORT_MIDSUMMER: return "Midsummer";
    case QUEST_SORT_BREWFEST: return "Brewfest";
    case QUEST_SORT_JEWELCRAFTING: return "Jewelcrafting";
    default: return "sort " + std::to_string(sortId);
    }
}

std::string PlayerbotQuestGrounding::GetQuestZoneName(Quest const* quest)
{
    int32 zoneOrSort = quest->GetZoneOrSort();
    if (!zoneOrSort)
        return "none"; // core records no zone/sort for this quest -- a known fact, not missing data.

    if (zoneOrSort > 0)
    {
        // Same lookup src/game/Commands/Commands.cpp uses to print a zone
        // name; no locale override here, matching this file's own existing
        // convention of not locale-resolving quest titles/objectives either.
        AreaEntry const* area = AreaEntry::GetById(uint32(zoneOrSort));
        if (!area || !area->Name) // broken/missing reference -- do not guess a name.
            return "unknown";
        return std::string(area->Name);
    }

    return GetQuestSortContextName(-zoneOrSort) + " (quest sort, not a place)";
}

void PlayerbotQuestGrounding::CollectPrerequisiteQuestTitles(uint32 questId, std::vector<std::string>& outTitles, std::set<uint32>* outIds)
{
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!quest)
        return;

    std::set<uint32> seen;

    // Quest::prevQuests (int32, signed) already combines this quest's own
    // PrevQuestId with any other quest's NextQuestId that cross-links back
    // to it -- both computed and validated by ObjectMgr::LoadQuests()
    // itself (ObjectMgr.cpp), so the id is read as-is, never re-derived.
    for (int32 prevId : quest->prevQuests)
    {
        if (!prevId)
            continue;

        uint32 prevQuestId = uint32(abs(prevId));
        if (!seen.insert(prevQuestId).second)
            continue; // already added from prevQuests or prevChainQuests below.

        Quest const* prevQuest = sObjectMgr.GetQuestTemplate(prevQuestId);
        if (prevQuest) // unresolved reference -- skip rather than guess a title.
        {
            outTitles.push_back(prevQuest->GetTitle());
            if (outIds)
                outIds->insert(prevQuestId);
        }
    }

    // Quest::prevChainQuests (uint32, unsigned) is the same idea for the
    // stricter NextQuestInChain relation -- a separate core-computed vector,
    // so checked separately rather than merged into the loop above.
    for (uint32 prevChainId : quest->prevChainQuests)
    {
        if (!seen.insert(prevChainId).second)
            continue;

        Quest const* prevQuest = sObjectMgr.GetQuestTemplate(prevChainId);
        if (prevQuest)
        {
            outTitles.push_back(prevQuest->GetTitle());
            if (outIds)
                outIds->insert(prevChainId);
        }
    }
}

void PlayerbotQuestGrounding::CollectFollowUpQuestTitles(uint32 questId, std::vector<std::string>& outTitles, std::set<uint32>* outIds)
{
    // Mirror image of CollectPrerequisiteQuestTitles() above: rather than
    // trust only `questId`'s own GetNextQuestId()/GetNextQuestInChain()
    // (which can each name only one quest, missing a class/faction-specific
    // branch that a LATER quest declares via its own PrevQuestId instead),
    // this checks every other quest template's already core-validated
    // prevQuests/prevChainQuests for a reference back to `questId` -- the
    // exact same data CollectPrerequisiteQuestTitles() reads, just from the
    // other quest's side. No core changes; ObjectMgr::GetQuestTemplates()
    // is the same full-map accessor QuestValues.cpp's
    // EntryQuestRelationMapValue::Calculate() already iterates.
    for (auto const& [otherQuestId, otherQuestPtr] : sObjectMgr.GetQuestTemplates())
    {
        if (otherQuestId == questId)
            continue;

        Quest const* other = otherQuestPtr.get();
        bool isFollowUp = false;

        for (int32 prevId : other->prevQuests)
        {
            if (prevId && uint32(abs(prevId)) == questId)
            {
                isFollowUp = true;
                break;
            }
        }

        if (!isFollowUp)
        {
            for (uint32 prevChainId : other->prevChainQuests)
            {
                if (prevChainId == questId)
                {
                    isFollowUp = true;
                    break;
                }
            }
        }

        if (isFollowUp)
        {
            outTitles.push_back(other->GetTitle());
            if (outIds)
                outIds->insert(otherQuestId);
        }
    }
}

std::string PlayerbotQuestGrounding::BuildQuestContextBlock(const std::string& message, Player* speaker)
{
    // [QUEST GROUNDING DIAG] temporary trace (2026-09-19) -- live bug: a
    // real, tooltip-verified quest hyperlink (e.g. [Verog the Dervish]) does
    // not get grounded, while itemlinks in the same chat do. No behavior
    // change; remove once root-caused. Logs (1) the raw message whenever it
    // contains a literal "Hquest:" substring, regardless of whether
    // ExtractAllQuestIds()'s regex actually matches it, (2) every questId
    // that regex did extract, or an explicit mismatch line when it found
    // none despite "Hquest:" being present, (3) per extracted id, whether
    // sObjectMgr.GetQuestTemplate() actually resolves it, and (4) whether
    // the final block ends up empty or not.
    bool const diagHasHquestSubstring = message.find("Hquest:") != std::string::npos;
    if (diagHasHquestSubstring)
        sLog.outString("[QUEST GROUNDING DIAG] raw message contains 'Hquest:': %s", message.c_str());

    std::set<uint32> questIds = ChatHelper::ExtractAllQuestIds(message);

    if (diagHasHquestSubstring)
    {
        if (questIds.empty())
            sLog.outString("[QUEST GROUNDING DIAG] 'Hquest:' present but ExtractAllQuestIds() extracted 0 ids -- parser/regex mismatch");
        else
            for (uint32 diagQuestId : questIds)
                sLog.outString("[QUEST GROUNDING DIAG] extracted questId=%u", diagQuestId);
    }

    if (questIds.empty())
        return "";

    return BuildQuestContextBlockForIds(questIds, speaker, nullptr, diagHasHquestSubstring);
}

std::string PlayerbotQuestGrounding::BuildQuestContextBlock(std::set<uint32> const& questIds, Player* speaker, std::set<uint32>* outResolvedIds, std::set<uint32>* outLinkableQuestIds)
{
    // 2026-09-19 follow-up-grounding addition -- see the header comment on
    // this overload. No [QUEST GROUNDING DIAG] tracing here (diagEnabled=
    // false): that tracing is specific to the raw chat message/regex path
    // the other overload covers.
    return BuildQuestContextBlockForIds(questIds, speaker, outResolvedIds, false, outLinkableQuestIds);
}

std::string PlayerbotQuestGrounding::BuildQuestContextBlockForIds(std::set<uint32> const& questIds, Player* speaker, std::set<uint32>* outResolvedIds, bool diagEnabled, std::set<uint32>* outLinkableQuestIds)
{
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
        {
            // [QUEST GROUNDING DIAG] see the trace comment on the
            // message-based overload above -- confirms/refutes the "id not
            // in this fork's quest_template table" hypothesis directly.
            // Temporary, no behavior change (still skips exactly as
            // before); never fires from the id-based overload (diagEnabled
            // is always false there).
            if (diagEnabled)
                sLog.outString("[QUEST GROUNDING DIAG] questId=%u extracted but sObjectMgr.GetQuestTemplate() returned NULL (no such quest_template row)", questId);
            continue; // unknown/removed quest id -- nothing authoritative to report, skip rather than guess.
        }

        ++resolvedCount;
        if (outResolvedIds)
            outResolvedIds->insert(questId);
        if (outLinkableQuestIds)
            outLinkableQuestIds->insert(questId);

        out << "- id=" << quest->GetQuestId() << " title=\"" << quest->GetTitle() << "\""
            << " level=" << quest->GetQuestLevel()
            << " zone=\"" << GetQuestZoneName(quest) << "\"\n";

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
                int32 reqCreatureOrGoId = quest->ReqCreatureOrGOId[i];
                std::string name = GetRequirementName(reqCreatureOrGoId);
                if (!name.empty()) // unresolved creature/GO template -- skip rather than guess a name.
                {
                    if (!requiresLine.empty())
                        requiresLine += "; ";
                    // Real spawn location for this objective creature/object
                    // (2026-09-19 addition) -- same ">0 Creature <0 Gameobject"
                    // sign convention GetRequirementName() itself already
                    // follows (Quest.h), so an interact/kill/find objective's
                    // NPC gets the same authoritative location a questgiver/
                    // turn-in NPC does, rather than leaving the LLM to guess
                    // where to send the player (e.g. "find Mankrik's Wife").
                    std::vector<std::string> reqZones = reqCreatureOrGoId < 0
                        ? GetGameObjectSpawnZones(uint32(-reqCreatureOrGoId))
                        : GetCreatureSpawnZones(uint32(reqCreatureOrGoId));
                    requiresLine += name + FormatSpawnLocationSuffix(reqZones) + " x" + std::to_string(quest->ReqCreatureOrGOCount[i]);
                    if (speakerStatus)
                        requiresLine += " (" + std::to_string(speakerStatus->m_creatureOrGOcount[i]) + "/" + std::to_string(quest->ReqCreatureOrGOCount[i]) + ")";
                }
            }
        }
        if (!requiresLine.empty())
            out << "  requires: " << requiresLine << "\n";

        // Questgiver/turn-in NPC or object names (2026-09-18 addition) --
        // see CollectQuestRelationNames() and the class comment in the
        // header for what this reads and why. "unknown" (never a guess) is
        // reported when core data has no relation entry for this quest; a
        // quest with more than one valid questgiver/turn-in shows all of
        // them (capped) rather than picking one at random.
        std::vector<std::string> questGivers;
        CollectQuestRelationNames(questId, false, questGivers);
        out << "  questgiver: " << FormatRelationNames(questGivers) << "\n";

        std::vector<std::string> questTakers;
        CollectQuestRelationNames(questId, true, questTakers);
        out << "  turnin: " << FormatRelationNames(questTakers) << "\n";

        // Prerequisite/follow-up quest titles (2026-09-19 addition) -- see
        // CollectPrerequisiteQuestTitles()/CollectFollowUpQuestTitles() and
        // the class comment in the header for what this reads and why.
        // "none" (a confirmed fact from core data, never a guess) is
        // reported when no prerequisite/follow-up is recorded; a quest with
        // more than one shows all of them (capped), not just one.
        std::vector<std::string> prerequisites;
        CollectPrerequisiteQuestTitles(questId, prerequisites, outLinkableQuestIds);
        out << "  prerequisite: " << FormatRelationNames(prerequisites, "none") << "\n";

        std::vector<std::string> followUps;
        CollectFollowUpQuestTitles(questId, followUps, outLinkableQuestIds);
        out << "  followup: " << FormatRelationNames(followUps, "none") << "\n";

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
    {
        // [QUEST GROUNDING DIAG] see the trace comment on the message-based
        // overload above. Temporary, no behavior change (still returns ""
        // exactly as before); never fires from the id-based overload.
        if (diagEnabled)
            sLog.outString("[QUEST GROUNDING DIAG] quest block EMPTY (0 of %zu extracted questId(s) resolved to a template)", questIds.size());
        return ""; // every quest link failed to resolve -- nothing authoritative to add.
    }

    out << "</quest data>";
    std::string result = out.str();

    // [QUEST GROUNDING DIAG] see the trace comment on the message-based
    // overload above. Temporary, no behavior change (still returns result
    // exactly as before); never fires from the id-based overload.
    if (diagEnabled)
        sLog.outString("[QUEST GROUNDING DIAG] quest block NONEMPTY (%zu of %zu extracted questId(s) resolved, %zu chars)", resolvedCount, questIds.size(), result.size());

    return result;
}
