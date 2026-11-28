#pragma once

#include <cstdint>

namespace ai
{
    // START_ZONE_LOCK_20261018 (AiPlayerbot.StartZoneLockMaxLevel)
    //
    // Organic bots (TESTBOT with TestbotOrganicProgression, the same accounts
    // PlayerbotAIConfig::IsOrganicCreateBotAccount reports) below the lock
    // level stay in their racial start area for everything they decide on
    // their own: travel destinations of every purpose, rpg targets, grind
    // targets and the random move. Combat, looting and everything a real
    // player orders (master, real player in the group, "focus travel", go,
    // GM commands, teleports, taxis) are not affected. A bot that is outside
    // its start area anyway (it was there before the lock or at login, it
    // chased a mob over the border) is brought back, see ReturnState. A bot a
    // GM moved during the session is left where the GM put it (GM exception,
    // ReturnState::externalTeleport).
    //
    // This header is the auditable part: the start area table and the pure
    // decisions. No MaNGOS types. The terrain lookup lives in TravelMgr.cpp
    // (TravelMgr::IsInStartArea, TravelMgr::GetStartZoneLock), the return of
    // a bot that is already outside in TravelMgr::UpdateStartZoneReturn.
    //
    // How the table was built (all from files in this repository, no database):
    // - map and zone: sql/base/tw_world_playercreateinfo.sql plus
    //   sql/database_updates/world/20260620130000_world.sql (goblin, high elf).
    //   Every class of a race shares one start position.
    // - area ids, names and parent zones: sql/base/tw_world_area_template.sql
    //   (the core loads AreaEntry from area_template, not from a DBC). The
    //   area hierarchy there is flat: every sub area has its zone as parent,
    //   so Red Cloud Mesa (220), Camp Narache (221) and Bloodhoof Village
    //   (222) are all direct children of Mulgore (215). A zone level check
    //   would never stop a Tauren from walking to Bloodhoof Village.
    // - which sub areas form the start area: the area grid of data/maps
    //   (*.map files) sampled every 33 yards within 1500 yards of each start
    //   position. Listed are the sub area at the start position, the sub areas
    //   enclosed by it, and the cave/building (WMO) areas of the start quests.
    // At runtime TravelMgr checks once per race that the start position from
    // playercreateinfo (sObjectMgr.GetPlayerInfo) lies on the listed map, in
    // the listed zone and in one of the listed areas. If not, the lock is off
    // for that race and an error is logged: never a frozen bot.
    //
    // A position is in the start area when its area (terrain lookup, WMO area
    // first) or one of that area's parents is listed. An entry that is a zone
    // (goblin: Blackstone Island) therefore covers the whole zone. Cells of
    // the bare parent zone (area == zone, e.g. plain "Mulgore") are outside.
    namespace start_zone_lock
    {
        // A point farther than this from the start position is outside
        // without an area lookup. Largest start area measured on the area
        // grid: Blackstone Island, 1839 yards from the goblin start position;
        // Red Cloud Mesa reaches 1207 yards.
        constexpr float CANDIDATE_RADIUS = 2500.0f;

        // START_ZONE_LOCK_20261018 (return): the lock applies wherever the bot
        // is (TravelMgr::GetStartZoneLock no longer looks at its distance or
        // zone). A bot outside its start area is brought back by
        // TravelMgr::UpdateStartZoneReturn: first on foot through the normal
        // travel target and the normal movement (TravelNodeMap route or the
        // native PathFinder; MoveTo2 never dispatches a straight line when no
        // path resolves), then, only when that is impossible or keeps failing,
        // once per session by teleport to the playercreateinfo position.
        //
        // Walk only when the bot is on its start map and at most this far
        // (2D) from the start position. Every start area lies within 1839
        // yards of it (see CANDIDATE_RADIUS), so this covers its neighbourhood.
        constexpr float RETURN_WALK_RADIUS = 3000.0f;

        // Per bot timing (milliseconds). Nothing below runs more often than
        // once per RETURN_CHECK_MS per bot, and only for bots below the lock level.
        constexpr std::uint32_t RETURN_CHECK_MS = 10000;
        // Outside for at least this long (continuously) before anything is
        // done: a combat chase over the border or a GM .tele to have a look is
        // not answered at once.
        constexpr std::uint32_t RETURN_GRACE_MS = 30000;
        // A walk that got no RETURN_PROGRESS_YARDS closer for this long failed.
        constexpr std::uint32_t RETURN_NO_PROGRESS_MS = 150000;
        constexpr float RETURN_PROGRESS_YARDS = 15.0f;
        // Failed walks before the teleport; wait after failure n:
        // RETURN_BACKOFF_MS << (n - 1).
        constexpr std::uint32_t RETURN_MAX_WALKS = 3;
        constexpr std::uint32_t RETURN_BACKOFF_MS = 30000;
        // Nothing left to try (teleport off or already used this session):
        // wait this long, then start over with walking.
        constexpr std::uint32_t RETURN_GIVE_UP_MS = 30 * 60 * 1000;
        // Server wide teleport budget per minute.
        constexpr std::uint32_t RETURN_TELEPORTS_PER_MINUTE = 10;

        // Per bot, in PlayerbotAI; only touched on the bot's own update thread.
        // Lives as long as the PlayerbotAI, i.e. one login session.
        struct ReturnState
        {
            std::uint32_t nextCheckMs = 0;
            std::uint32_t outsideSinceMs = 0;   // 0: not outside (or not locked)
            std::uint32_t nextActionMs = 0;     // back-off after a failure
            bool walking = false;               // a return walk is in progress
            std::uint32_t progressMs = 0;       // last time the walk got closer
            float bestDistance = 0.0f;          // closest 2D distance of this walk
            std::uint8_t failures = 0;          // failed walks since the last arrival
            bool relocated = false;             // teleport used this session
            bool gaveUp = false;
            // START_ZONE_LOCK_20261018 (GM exception): the bot's recall
            // position (Player::GetRecallPosition) as first seen this session.
            // Core GM commands that move another player save the target's
            // recall position first; nothing else does after login, and this
            // module never does. A change therefore means a GM moved the bot.
            bool recallKnown = false;
            std::uint32_t recallMap = 0;
            float recallX = 0.0f, recallY = 0.0f, recallZ = 0.0f;
            bool externalTeleport = false;      // lock and return off for this session
        };

        // True when the recall position differs from the snapshot. Exact
        // compare on purpose: the core copies the values, it never recomputes.
        inline bool RecallChanged(ReturnState const& s, std::uint32_t map, float x, float y, float z)
        {
            return s.recallKnown && (map != s.recallMap || x != s.recallX || y != s.recallY || z != s.recallZ);
        }

        enum class ReturnStep : std::uint8_t
        {
            Walk,       // set the return travel target
            Relocate,   // teleport to the start position
            GiveUp,     // nothing allowed: wait RETURN_GIVE_UP_MS
        };

        // What to do for a bot that has been outside long enough and is free
        // to act (alive, no combat, no forced target, no search running).
        inline ReturnStep ChooseReturnStep(bool sameMap, float distance2d, std::uint32_t failures,
            bool relocated, bool teleportEnabled)
        {
            if (sameMap && distance2d <= RETURN_WALK_RADIUS && failures < RETURN_MAX_WALKS)
                return ReturnStep::Walk;
            if (teleportEnabled && !relocated)
                return ReturnStep::Relocate;
            return ReturnStep::GiveUp;
        }

        inline std::uint32_t ReturnBackoffMs(std::uint32_t failures)
        {
            if (!failures)
                return 0;
            std::uint32_t const shift = failures > 4 ? 4 : failures - 1;
            return RETURN_BACKOFF_MS << shift;
        }

        // Wrap safe "a is at or after b" for WorldTimer::getMSTime values.
        inline bool TimeReached(std::uint32_t now, std::uint32_t at)
        {
            return std::int32_t(now - at) >= 0;
        }

        constexpr std::uint32_t MAX_AREAS = 6;

        struct StartArea
        {
            std::uint32_t race;
            std::uint32_t mapId;
            std::uint32_t zoneId;                 // playercreateinfo.zone
            char const* name;
            std::uint32_t areas[MAX_AREAS];       // area_template.entry, 0 terminated
            // EARLY_TESTBOT_UNBLOCK_20261022: cells of the bare start zone
            // (area == zoneId, no sub area) count as inside when they lie at
            // most this far (2D) from the playercreateinfo position. 0: never.
            // Only set where the start quests' own creatures and objects
            // stand on bare zone cells (High Elf, see below).
            float zoneCellRadius;
        };

        // race -> start area. Area names as in area_template.
        constexpr StartArea START_AREAS[] =
        {
            // Human: Elwynn Forest (12). Northshire Valley 9, Northshire Abbey 24
            // (WMO), Echo Ridge Mine 34, Northshire Vineyards 59, Northshire River 23.
            { 1, 0, 12, "Northshire Valley", { 9, 24, 34, 59, 23, 0 } },
            // Orc: Durotar (14). Valley of Trials 363, The Den 364 (WMO),
            // Burning Blade Coven 365 (cave).
            { 2, 1, 14, "Valley of Trials", { 363, 364, 365, 0, 0, 0 } },
            // Dwarf: Dun Morogh (1). Coldridge Valley 132, Anvilmar 77 (WMO).
            // Coldridge Pass 800 (the tunnel to Kharanos) is outside.
            { 3, 0, 1, "Coldridge Valley", { 132, 77, 0, 0, 0, 0 } },
            // Night Elf: Teldrassil (141). Shadowglen 188, Aldrassil 256,
            // Shadowthread Cave 257, Fel Rock 258.
            { 4, 1, 141, "Shadowglen", { 188, 256, 257, 258, 0, 0 } },
            // Undead: Tirisfal Glades (85). Deathknell 154, Night Web's Hollow
            // 155, Shadow Grave 2117.
            { 5, 0, 85, "Deathknell", { 154, 155, 2117, 0, 0, 0 } },
            // Tauren: Mulgore (215). Red Cloud Mesa 220, Camp Narache 221 (the
            // start position), Brambleblade Ravine 358, Kodo Rock 637, Red
            // Cloud Roost 5096 (Turtle). Stonebull Lake 223 and Bloodhoof
            // Village 222 are outside.
            { 6, 1, 215, "Red Cloud Mesa / Camp Narache", { 220, 221, 358, 637, 5096, 0 } },
            // Gnome: same start as the dwarf.
            { 7, 0, 1, "Coldridge Valley", { 132, 77, 0, 0, 0, 0 } },
            // Troll: same start as the orc.
            { 8, 1, 14, "Valley of Trials", { 363, 364, 365, 0, 0, 0 } },
            // Goblin (Turtle): Blackstone Island (5536), an island start zone;
            // the whole zone (all its sub areas are area level 5).
            { 9, 1, 5536, "Blackstone Island", { 5536, 0, 0, 0, 0, 0 } },
            // High Elf (Turtle): Thalassian Highlands (5225). Brinthilien 5533
            // (the start position), Silver Sun Mine 3881 (adjacent, level 0).
            // EARLY_TESTBOT_UNBLOCK_20261022: plus bare 5225 cells within 420
            // yards. Measured on the area grid of data-7272-new/maps: the
            // spawns needed by the Brinthilien quests below level 5 (41188
            // boars 25 of 58, 41189 lynxes 24 of 49, 41190 Forest
            // Hawkstriders 23 of 23, 41191 daisies 42 of 70, 41193 Blood Elf
            // Spies 15 of 15 and Veloren) stand on bare zone cells, the
            // farthest at 400 yards. Named sub areas (Thaumarium, Anasterian
            // Park, Silver Covenant Camp, ...) and other zones (Eastern
            // Plaguelands) stay outside whatever their distance.
            { 10, 0, 5225, "Brinthilien", { 5533, 3881, 0, 0, 0, 0 }, 420.0f },
        };

        inline StartArea const* Find(std::uint32_t race)
        {
            for (StartArea const& start : START_AREAS)
                if (start.race == race)
                    return &start;
            return nullptr;
        }

        inline bool Lists(StartArea const& start, std::uint32_t areaId)
        {
            if (!areaId)
                return false;
            for (std::uint32_t area : start.areas)
            {
                if (!area)
                    break;
                if (area == areaId)
                    return true;
            }
            return false;
        }

        // EARLY_TESTBOT_UNBLOCK_20261022: a bare start zone cell (the area
        // lookup returned the zone itself) close enough to the start position.
        inline bool AcceptsZoneCell(StartArea const& start, std::uint32_t areaId, float distance2d)
        {
            return start.zoneCellRadius > 0.0f && areaId && areaId == start.zoneId && distance2d <= start.zoneCellRadius;
        }

        // maxLevel 0 disables the lock. Levels 1..maxLevel-1 are locked.
        inline bool LevelLocked(std::uint32_t maxLevel, std::uint32_t botLevel)
        {
            return maxLevel && botLevel < maxLevel;
        }
    }
}
