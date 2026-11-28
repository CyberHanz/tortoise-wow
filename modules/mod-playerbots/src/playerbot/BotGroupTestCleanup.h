#pragma once

// BOT_GROUP_TEST_CLEANUP_20261111. Temporary, pre-login maintenance only.
#include "AccountMgr.h"
#include "Config/Config.h"
#include "Database/DatabaseEnv.h"
#include "Group/Group.h"
#include "Log.h"
#include "Maps/Map.h"
#include "ObjectMgr.h"
#include "PlayerbotAIConfig.h"
#include "World.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace bot_group_test_cleanup
{
    inline constexpr char Marker[] = "BOT_GROUP_TEST_CLEANUP_20261111";
    using Roster = std::vector<uint32>;
    using Approvals = std::map<uint32, Roster>;

    struct Counts
    {
        uint32 planned = 0;
        uint32 removed = 0;
        uint32 skipped = 0;
        uint32 protectedGroups = 0;
        uint32 failed = 0;

        void Log(std::string const& mode) const
        {
            sLog.outString("%s event=summary mode=%s would_remove=%u removed=%u skipped=%u protected=%u failed=%u",
                Marker, mode.c_str(), planned, removed, skipped, protectedGroups, failed);
        }
    };

    inline bool ReadGuid(std::string const& token, uint32& guid)
    {
        auto const parsed = std::from_chars(token.data(), token.data() + token.size(), guid);
        return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size() && guid != 0;
    }

    inline bool ReadApprovals(std::filesystem::path const& path, Approvals& approvals)
    {
        std::ifstream file(path);
        if (!file)
        {
            sLog.outError("%s event=abort reason=manifest_unreadable", Marker);
            return false;
        }

        bool reviewed = false;
        bool invalid = false;
        unsigned lineNumber = 0;
        for (std::string line; std::getline(file, line);)
        {
            ++lineNumber;
            std::istringstream row(line);
            std::string token;
            if (!(row >> token) || token.front() == '#')
                continue;

            if (!reviewed)
            {
                std::string scope;
                if (token != Marker || !(row >> scope) || scope != "overworld-reviewed" || (row >> token))
                {
                    invalid = true;
                    break;
                }
                reviewed = true;
                continue;
            }

            uint32 leader = 0;
            if (!ReadGuid(token, leader))
            {
                invalid = true;
                break;
            }

            Roster members;
            bool valid = true;
            while (row >> token)
            {
                uint32 member = 0;
                if (!ReadGuid(token, member) || members.size() >= MAX_RAID_SIZE)
                {
                    valid = false;
                    break;
                }
                members.push_back(member);
            }
            if (!valid || members.size() < 2 || !std::is_sorted(members.begin(), members.end()) ||
                std::adjacent_find(members.begin(), members.end()) != members.end() ||
                !std::binary_search(members.begin(), members.end(), leader) ||
                !approvals.emplace(leader, std::move(members)).second)
            {
                invalid = true;
                break;
            }
        }

        if (invalid || file.bad() || !file.eof() || !reviewed || approvals.empty())
        {
            sLog.outError("%s event=abort reason=invalid_manifest line=%u", Marker, lineNumber);
            return false;
        }
        return true;
    }

    inline bool DedicatedBotAccount(std::string_view name)
    {
        for (std::string_view prefix : {"TESTBOT", "RNDBOT"})
        {
            if (name.size() > prefix.size() && name.substr(0, prefix.size()) == prefix)
                return std::all_of(name.begin() + prefix.size(), name.end(),
                    [](char c) { return c >= '0' && c <= '9'; });
        }
        return false;
    }

    inline char const* ProtectionReason(Group& group, uint32 leader, Roster const& approved)
    {
        if (group.isBGGroup() || group.isInLFG())
            return "bg_or_lfg_group";
        if (!group.GetBoundInstances().empty())
            return "loaded_group_instance";
        if (!group.GetRolls().empty())
            return "active_loot_roll";
        if (!group.isRaidGroup() && group.GetMembersCount() > MAX_GROUP_SIZE)
            return "invalid_party_size";
        if (!group.GetLeaderGuid().IsPlayer() || group.GetLeaderGuid().GetCounter() != leader)
            return "leader_changed";

        Roster loaded;
        for (auto const& slot : group.GetMemberSlots())
        {
            if (!slot.guid.IsPlayer() || sObjectMgr.GetPlayer(slot.guid))
                return "unknown_or_loaded_member";
            loaded.push_back(slot.guid.GetCounter());
        }
        std::sort(loaded.begin(), loaded.end());
        if (loaded != approved)
            return "loaded_roster_changed";

        // Query the persisted roster as well. LoadGroups can skip a broken bind
        // or member row, and a missing in-memory bind alone is insufficient.
        std::unique_ptr<QueryResult> rows(CharacterDatabase.PQuery(
            "SELECT g.leaderGuid, gm.memberGuid, COALESCE(c.account,0), "
            "COALESCE(c.online,1), COALESCE(c.map,4294967295), "
            "EXISTS(SELECT 1 FROM group_instance gi WHERE gi.leaderGuid=g.leaderGuid), "
            "EXISTS(SELECT 1 FROM character_instance ci WHERE ci.guid=gm.memberGuid), "
            "EXISTS(SELECT 1 FROM character_battleground_data bg WHERE bg.guid=gm.memberGuid), "
            "EXISTS(SELECT 1 FROM character_bgqueue bq WHERE bq.playerGUID=gm.memberGuid), "
            "EXISTS(SELECT 1 FROM group_member other WHERE other.memberGuid=gm.memberGuid AND other.groupId<>gm.groupId) "
            "FROM `groups` g JOIN group_member gm ON gm.groupId=g.groupId "
            "LEFT JOIN characters c ON c.guid=gm.memberGuid "
            "WHERE g.groupId=%u ORDER BY gm.memberGuid", group.GetId()));
        if (!rows)
            return "stored_roster_unavailable";

        Roster stored;
        do
        {
            Field* fields = rows->Fetch();
            uint32 const member = fields[1].GetUInt32();
            uint32 const account = fields[2].GetUInt32();
            if (fields[0].GetUInt32() != leader)
                return "stored_leader_changed";
            if (!member || !account || fields[3].GetBool())
                return "unknown_or_online_member";
            if (fields[5].GetBool() || fields[6].GetBool())
                return "stored_instance_bind";
            if (fields[7].GetBool() || fields[8].GetBool())
                return "stored_pvp_context";
            if (fields[9].GetBool())
                return "member_in_multiple_groups";

            MapEntry const* map = sMapStorage.LookupEntry<MapEntry>(fields[4].GetUInt32());
            if (!map || map->mapType != MAP_COMMON)
                return "protected_or_unknown_map";

            ObjectGuid const guid(HIGHGUID_PLAYER, member);
            std::string accountName;
            if (sObjectMgr.GetPlayerAccountIdByGUID(guid) != account || !sAccountMgr.GetName(account, accountName))
                return "unknown_account";
            if (!DedicatedBotAccount(accountName) || sAccountMgr.GetSecurity(account) != SEC_PLAYER ||
                sPlayerbotAIConfig.population.IsProtectedGuid(member))
                return "human_or_protected_account";

            stored.push_back(member);
        } while (rows->NextRow());

        return stored == approved ? nullptr : "stored_roster_changed";
    }

    inline std::string RosterText(Roster const& members)
    {
        std::string text;
        for (uint32 member : members)
        {
            if (!text.empty())
                text += ',';
            text += std::to_string(member);
        }
        return text;
    }

    inline bool VerifyRemoval(uint32 groupId, uint32 leader)
    {
        std::unique_ptr<QueryResult> rows(CharacterDatabase.PQuery(
            "SELECT EXISTS(SELECT 1 FROM `groups` WHERE groupId=%u OR leaderGuid=%u), "
            "EXISTS(SELECT 1 FROM group_member WHERE groupId=%u), "
            "EXISTS(SELECT 1 FROM group_instance WHERE leaderGuid=%u)",
            groupId, leader, groupId, leader));
        if (!rows)
            return false;
        Field* fields = rows->Fetch();
        return !fields[0].GetBool() && !fields[1].GetBool() && !fields[2].GetBool();
    }

    inline bool Run(std::string const& mode)
    {
        Counts counts;
        bool const dryRun = mode == "dry-run";
        if ((!dryRun && mode != "apply") || !sPlayerbotAIConfig.enabled ||
            sPlayerbotAIConfig.randomBotGroupNearby || World::IsStopped() || !sWorld.GetAllSessions().empty())
        {
            sLog.outError("%s event=abort reason=invalid_mode_or_startup_preconditions mode=%s", Marker, mode.c_str());
            counts.Log(mode);
            return false;
        }

        std::filesystem::path const configuredPath = sConfig.GetStringDefault("BotGroupTestCleanup.Manifest", "");
        std::error_code error;
        std::filesystem::path const manifest = configuredPath.is_absolute() ?
            std::filesystem::canonical(configuredPath, error) : std::filesystem::path{};
        if (error || manifest.empty() || !std::filesystem::is_regular_file(manifest, error) || error)
        {
            sLog.outError("%s event=abort reason=manifest_must_be_an_existing_absolute_file", Marker);
            counts.Log(mode);
            return false;
        }

        Approvals approvals;
        if (!ReadApprovals(manifest, approvals))
        {
            counts.Log(mode);
            return false;
        }

        auto receipt = manifest;
        receipt += ".used";
        auto const completion = receipt / "complete";
        if (!dryRun)
        {
            bool const used = std::filesystem::exists(receipt, error);
            if (error || used)
            {
                bool const complete = !error && std::filesystem::is_directory(completion, error);
                sLog.outString("%s event=%s reason=%s", Marker, complete ? "skip" : "abort",
                    complete ? "manifest_already_consumed" : "cleanup_receipt_incomplete_or_unavailable");
                counts.skipped = uint32(approvals.size());
                counts.Log(mode);
                return complete;
            }
        }

        // Runtime LFG/LFT state is empty at this point in startup. Historical
        // overworld context is part of the operator's explicit approval.
        // Persisted LFT listings can refer to members by name in signup data.
        std::unique_ptr<QueryResult> listings(WorldDatabase.Query("SELECT COUNT(*) FROM lft_user_groups"));
        if (!listings || listings->Fetch()[0].GetUInt64() != 0)
        {
            sLog.outError("%s event=abort reason=lft_listings_present_or_unavailable", Marker);
            counts.protectedGroups = uint32(approvals.size());
            counts.Log(mode);
            return false;
        }

        // Claim once even when every approved roster has changed. Leave the
        // receipt after partial failure for operator review.
        if (!dryRun && !std::filesystem::create_directory(receipt, error))
        {
            sLog.outError("%s event=abort reason=cannot_claim_manifest", Marker);
            counts.Log(mode);
            return false;
        }

        // Snapshot lookup keys before any mutation. The ID is only a transient
        // lookup key; authorization is always leader and exact full roster.
        std::map<uint32, uint32> byLeader;
        for (auto it = sObjectMgr.GetGroupMapBegin(); it != sObjectMgr.GetGroupMapEnd(); ++it)
        {
            uint32 const leader = it->second->GetLeaderGuid().GetCounter();
            if (!approvals.count(leader))
                ++counts.protectedGroups;
            else if (!byLeader.emplace(leader, it->first).second)
                byLeader[leader] = 0;
        }
        sLog.outString("%s event=protect reason=not_approved groups=%u", Marker, counts.protectedGroups);

        for (auto const& [leader, members] : approvals)
        {
            if (World::IsStopped())
            {
                sLog.outError("%s event=abort reason=startup_stop_requested", Marker);
                counts.Log(mode);
                return false;
            }
            std::string const roster = RosterText(members);
            auto const found = byLeader.find(leader);
            Group* group = found == byLeader.end() || !found->second ? nullptr :
                sObjectMgr.GetGroupById(found->second);
            if (!group)
            {
                ++counts.skipped;
                sLog.outString("%s event=skip reason=missing_or_ambiguous_leader leader=%u roster=%s",
                    Marker, leader, roster.c_str());
                continue;
            }
            if (char const* reason = ProtectionReason(*group, leader, members))
            {
                ++counts.protectedGroups;
                sLog.outString("%s event=protect reason=%s leader=%u roster=%s", Marker, reason, leader, roster.c_str());
                continue;
            }

            if (dryRun)
            {
                ++counts.planned;
                sLog.outString("%s event=would_remove leader=%u roster=%s raid=%u",
                    Marker, leader, roster.c_str(), unsigned(group->isRaidGroup()));
                continue;
            }

            uint32 const groupId = group->GetId();
            group->Disband();
            sObjectMgr.RemoveGroup(group);
            delete group;
            if (!VerifyRemoval(groupId, leader))
            {
                ++counts.failed;
                sLog.outError("%s event=abort reason=persistence_unverified leader=%u roster=%s",
                    Marker, leader, roster.c_str());
                counts.Log(mode);
                return false;
            }
            ++counts.removed;
            sLog.outString("%s event=removed leader=%u roster=%s", Marker, leader, roster.c_str());
        }

        if (!dryRun && !std::filesystem::create_directory(completion, error))
        {
            sLog.outError("%s event=abort reason=cannot_complete_receipt", Marker);
            counts.Log(mode);
            return false;
        }

        counts.Log(mode);
        return true;
    }
}
