#ifndef _PLAYERBOT_QUESTGROUNDING_H
#define _PLAYERBOT_QUESTGROUNDING_H

#include <set>
#include <string>
#include <vector>

class Player;
class Quest;

// Quest grounding for the LLM chat pipeline. Mirrors
// ChatHelper::BuildItemContextBlock() (see PlayerbotChatAI.cpp's "<pre
// prompt>" item-data block) but for quest links: turns a real in-game quest
// link such as [Need for a Cure] into authoritative server quest data --
// title, level, start/quest zone, objective summary, requirement
// names/counts, questgiver/turn-in NPC or object names, prerequisite and
// follow-up quest titles, and (when the current speaker is known) their own
// status/progress on that quest -- instead of leaving the LLM to guess from
// the bare title alone.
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
//   - ObjectMgr's own creature/GO quest-relation maps (questgiver + turn-in,
//     2026-09-18 addition), via the ai::QuestObjectMgr accessor
//     mod-playerbots' own EntryQuestRelationMapValue (strategy/values/
//     QuestValues.h/.cpp) already uses for the same reason: only the
//     creature-questgiver map has a public full-map getter on ObjectMgr
//     itself, so the other three (creature turn-in, GO questgiver, GO
//     turn-in) go through that existing accessor instead of a new one.
//   - Quest's own prevQuests/prevChainQuests vectors (prerequisite/follow-up
//     quests, 2026-09-19 addition) -- already computed and validated by
//     ObjectMgr::LoadQuests() itself from PrevQuestId/NextQuestId/
//     NextQuestInChain, never re-derived here.
//   - Quest::GetZoneOrSort(), resolved via AreaEntry::GetById()->Name (the
//     same lookup src/game/Commands/Commands.cpp uses) when positive, or
//     via SharedDefines.h's own QuestSort enum names when negative (a
//     "sort"/category, not a place) -- 2026-09-19 addition.
//   - (2026-09-19 follow-up-grounding addition) nothing new reused here --
//     PlayerbotChatAI.cpp's own per-speaker "manual string::llmcontext_*"
//     short-term chat context mechanism (AiObjectContext, RAM-only, reset
//     on bot logout/AI-rebuild) now keeps a small deterministic-expiry
//     cache of the last successfully grounded quest id(s) per real
//     conversation partner, and calls the new id-based
//     BuildQuestContextBlock() overload below to rebuild a fresh block for
//     them on a linkless follow-up turn. This file has no idea that cache
//     exists -- it only gained a second, more general entry point.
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
    //
    // Thin wrapper: extracts ids via ChatHelper::ExtractAllQuestIds() (see
    // below), runs the [QUEST GROUNDING DIAG] tracing that is specific to
    // the raw message/regex path, then forwards to the id-based overload.
    static std::string BuildQuestContextBlock(const std::string& message, Player* speaker);

    // 2026-09-19 follow-up-grounding addition. Same rendering as the
    // message-based overload above, but for a caller that already has the
    // quest id(s) to ground -- e.g. PlayerbotChatAI.cpp rebuilding this
    // turn's block from its own short-term per-speaker "last successfully
    // grounded quest" cache when the current message has no Hquest link of
    // its own. Speaker status/progress is still read live from `speaker`
    // here, so a rebuilt block always reflects their CURRENT progress, not
    // a stale snapshot of whichever earlier turn first grounded these ids.
    // `outResolvedIds`, when non-null, is filled with exactly the ids that
    // actually resolved to a real quest template (a subset of `questIds`,
    // capped the same way the rendered block itself is) -- the only ids a
    // caller should ever feed back into its own cache; unresolved ids are
    // never guessed at or carried forward. No [QUEST GROUNDING DIAG]
    // tracing here -- that tracing is specific to the raw chat message/
    // regex path the other overload covers, not this one.
    //
    // `outLinkableQuestIds` (quest-link clickability, 2026-09-19 addition),
    // when non-null, is filled with EVERY quest id this block actually
    // resolved and reported real data for -- not just the primary
    // quest(s) in `questIds` (also covered by `outResolvedIds` above), but
    // also every prerequisite and follow-up quest named in the
    // "prerequisite:"/"followup:" lines below, since those titles are read
    // from real, already-resolved Quest templates too (see
    // CollectPrerequisiteQuestTitles()/CollectFollowUpQuestTitles()). This
    // is the set a caller should feed to a quest-title-to-link
    // post-processor (e.g. ChatHelper::LinkifyQuestMentions()) -- using
    // `outResolvedIds` alone for that would miss every prerequisite/
    // follow-up title this block also renders as plain text. An id that
    // fails to resolve is never added here either, same "don't guess" rule
    // as everywhere else in this file. Deliberately kept separate from
    // `outResolvedIds`: the follow-up short-term cache
    // (PlayerbotChatAI.cpp's "manual string::llmcontext_lastquest") must
    // keep tracking only the primary grounded quest(s), never silently pick
    // up a prerequisite/follow-up id as if it were itself the subject of
    // the conversation.
    static std::string BuildQuestContextBlock(std::set<uint32> const& questIds, Player* speaker, std::set<uint32>* outResolvedIds = nullptr, std::set<uint32>* outLinkableQuestIds = nullptr);

private:
    // Shared rendering core both public overloads above call into. Never
    // called with an empty `questIds` (both callers already handle that
    // case themselves). `diagEnabled` gates the [QUEST GROUNDING DIAG]
    // tracing -- true only from the message-based overload, and only when
    // that overload's own raw-message check found a literal "Hquest:"
    // substring; the id-based overload always passes false, since there is
    // no raw message here to trace.
    static std::string BuildQuestContextBlockForIds(std::set<uint32> const& questIds, Player* speaker, std::set<uint32>* outResolvedIds, bool diagEnabled, std::set<uint32>* outLinkableQuestIds = nullptr);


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

    // Questgiver/turn-in NPC or object names for `questId` (2026-09-18
    // addition). `involvedRelation` selects creature_involvedrelation/
    // gameobject_involvedrelation (turn-in) instead of
    // creature_questrelation/gameobject_questrelation (questgiver) --
    // core's own DB-loaded relation data, read via ai::QuestObjectMgr (see
    // the class comment above), never guessed. A quest can legitimately
    // have more than one valid entry in these tables; every one that
    // resolves to a real template is appended to `outNames` in whatever
    // order the (unordered) relation map yields it -- callers must not
    // treat the first entry as "the" answer. An object-type match is
    // suffixed " (object)" to distinguish it from an NPC in the combined
    // list; an unresolved template entry is skipped, same "don't guess a
    // name" rule as GetRequirementName() above.
    static void CollectQuestRelationNames(uint32 questId, bool involvedRelation, std::vector<std::string>& outNames);

    // Prerequisite quest titles for `questId` (2026-09-19 addition). Reads
    // only what ObjectMgr::LoadQuests() itself already computed and
    // validated at load time -- Quest::prevQuests (every quest id that
    // leads into this one, whether declared via this quest's own
    // PrevQuestId or cross-linked from another quest's own NextQuestId) and
    // Quest::prevChainQuests (the same for the stricter NextQuestInChain
    // chain relation) -- never re-derived or guessed here. Every id in both
    // vectors is already known-resolvable (LoadQuests() only records an id
    // after confirming that quest exists), but each is still resolved
    // defensively here and skipped, not guessed, if it somehow does not.
    // `outTitles` is left empty when core records no prerequisite for this
    // quest at all -- BuildQuestContextBlock() reports that case as "none"
    // (a confirmed fact), not "unknown" (missing/unresolvable data).
    // `outIds` (quest-link clickability, 2026-09-19 addition), when
    // non-null, receives the same quest id every time a title is pushed to
    // `outTitles` -- i.e. only ids that resolved to a real Quest template,
    // never a skipped/unresolved one.
    static void CollectPrerequisiteQuestTitles(uint32 questId, std::vector<std::string>& outTitles, std::set<uint32>* outIds = nullptr);

    // Follow-up quest titles for `questId` (2026-09-19 addition) -- the
    // mirror image of CollectPrerequisiteQuestTitles() above. A quest's own
    // GetNextQuestId()/GetNextQuestInChain() name at most one follow-up
    // each, but a quest can branch into several different follow-ups (e.g.
    // a class- or faction-specific continuation) that only the LATER quest
    // records, via its own PrevQuestId/NextQuestInChain -- so, exactly like
    // core's own reverse-linking of prevQuests at ObjectMgr::LoadQuests()
    // time, this checks every quest template's already-validated
    // Quest::prevQuests/prevChainQuests for a reference back to `questId`,
    // rather than only following `questId`'s own forward-pointing fields.
    // `outTitles` is left empty when no other quest template is recorded as
    // following this one -- reported as "none", same reasoning as above.
    // `outIds` (quest-link clickability, 2026-09-19 addition): same
    // contract as CollectPrerequisiteQuestTitles()'s own `outIds` above.
    static void CollectFollowUpQuestTitles(uint32 questId, std::vector<std::string>& outTitles, std::set<uint32>* outIds = nullptr);

    // Human-readable label for a quest's own GetZoneOrSort() (2026-09-19
    // addition). A positive value is a real zone/area id, resolved via the
    // same AreaEntry::GetById()->Name lookup core itself uses
    // (src/game/Commands/Commands.cpp); a negative value is a quest "sort"
    // (a profession/faction/seasonal category, not a place), labeled via
    // SharedDefines.h's own QuestSort enum names -- not guessed, since that
    // enum name IS the id's authoritative meaning; a sort id the enum does
    // not name falls back to the raw numeric id, same "don't invent a
    // detail we don't have" rule the rest of this file follows. Returns
    // "none" when GetZoneOrSort() is 0 (no zone/sort recorded -- a known
    // fact) or "unknown" when a nonzero value fails to resolve to a real
    // area (a broken/missing reference, not an absent one).
    static std::string GetQuestZoneName(Quest const* quest);
};

#endif
