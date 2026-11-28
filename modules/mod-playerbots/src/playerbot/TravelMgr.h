#pragma once

#include "strategy/AiObject.h"
#include <boost/functional/hash.hpp>
#include "GuidPosition.h"
#include "strategy/values/TravelValues.h"
#include "WorldSquare.h"
#include "TravelLevelGuard.h"
#include "AreaLevelCache.h" // AREA_LEVEL_CACHE_FIX_20261030
#include "FacilityVisit.h" // FACILITY_VISIT_20261030
#include <atomic> // AREA_LEVEL_CACHE_FIX_20261030
#include "StartZoneLock.h"
#include "TravelProgress.h" // TRAVEL_PROGRESS_20261122
#include "RouteSafety.h" // TRAVEL_GRAPH_REPAIR_20261031
#include "GroupTravelLevelGuard.h" // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119
#include "QuestTravelRecovery.h"
#include "TravelWorkRecovery.h"
#include "CreatureWorkRespawn.h"
#include "TravelDeadlockRecovery.h" // TRAVEL_DEADLOCK_RECOVERY_20261024
#include "QuestTravelSelection.h"
#include "OrganicQuestDiag.h" // ORGANIC_DIAG_M6_20261025
#include "OrganicQuestCycle.h" // QUEST_STEP_NO_COOLDOWN / QUEST_OBJECTIVE_WORK / QUEST_DRY_VISIT / QUEST_MOB_PRIORITY_20261024
#include "GroupObjectiveProgress.h" // GROUP_OBJECTIVE_PROGRESS_20261121
#include "QuestTakerWorkFocus.h" // QUESTITEM_TAKER_20261122

#include <ctime>
#include <memory> // QUEST_ACCEPT_LEVEL_M3_20261025
#include <unordered_set>

class Map;

namespace ai
{
	class GuidePosition;

	class MapTransfer
	{
	public:
		MapTransfer(const WorldPosition& pointFrom, const WorldPosition& pointTo, float portalLength = 0.1f)
			: pointFrom(pointFrom), pointTo(pointTo), portalLength(portalLength) {
		}
		float Distance(const WorldPosition& start, const WorldPosition& end) const { return (isUseful(start, end) ? (start.distance(pointFrom) + portalLength + pointTo.distance(end)) : 200000); }

		float FDist(const WorldPosition& start, const WorldPosition& end) const { return start.fDist(pointFrom) + portalLength + pointTo.fDist(end); }

		// QUEST_SELECTION_FIX_20261018: squared length of the whole route
		// start -> portal -> end, (a + portal + b)^2. Was a^2 + portal^2 + b^2,
		// which shortened every trip across maps (a boat trip looked like a
		// short walk).
		float sqDist(const WorldPosition& start, const WorldPosition& end) const { return quest_travel_selection::RouteSqDistance(start.sqDistance2d(pointFrom), portalLength, pointTo.sqDistance2d(end)); }

		WorldPosition GetPointFrom() const { return pointFrom; }
		WorldPosition GetPointTo() const { return pointTo; }
	private:
		bool isFrom(const WorldPosition& point) const { return point.getMapId() == pointFrom.getMapId(); }
		bool isTo(const WorldPosition& point) const { return point.getMapId() == pointTo.getMapId(); }

		bool isUseful(const WorldPosition& point) const { return isFrom(point) || isTo(point); }
		bool isUseful(const WorldPosition& start, const WorldPosition& end) const { return isFrom(start) && isTo(end); }

		float Distance(const WorldPosition& point) const { return isUseful(point) ? (isFrom(point) ? point.distance(pointFrom) : point.distance(pointTo)) : 200000; }

		WorldPosition pointFrom, pointTo;
		float portalLength = 0.1f;
	};

	// Search radii of RequestQuestTravelTargetAction, shared with the LLM
	// quest plan so both judge "in range" the same way.
	inline float QuestGiverSearchRange(uint32 level) { return quest_travel_selection::PickupSearchRange(level); }
	inline float ActiveQuestSearchRange(uint32 level) { return quest_travel_selection::ActiveQuestRange(level); }
	// QUEST_SELECTION_FIX_20261018: the pick-up fallback search (was the
	// unbounded 10,000 yard default for every level).
	inline float QuestGiverFallbackRange(uint32 level) { return quest_travel_selection::PickupFallbackRange(level); }

	class PlayerTravelInfo 
	{
	public:
		PlayerTravelInfo() {};
		PlayerTravelInfo(Player* player);
		
		const WorldPosition& GetPosition() const { return position; }
		Team GetTeam() const { return team; }
		uint32 GetLevel() const  { return level; }
        uint32 GetIdentitySeed() const { return identitySeed; }
		uint16 GetCurrentSkill(SkillType skillType) const  { return currentSkill[skillType]; }
		uint16 GetSkillMax(SkillType skillType) const { return skillMax[skillType]; }
		bool IsInRaid() const { return groupSize > 5; }
		bool IsInGroup() const { return groupSize > 1 && groupSize <= 5; }
		uint32 GetMoney() const { return money; }

		// Organic TESTBOT (TestbotOrganicProgression): non-quest travel uses
		// the level margin of TravelLevelGuard.h. False for everyone else.
		bool IsOrganic() const { return organic; }

		// QUEST_SELECTION_FIX_20261018: for the static race/class check of
		// quest pick-ups in the asynchronous search.
		uint32 GetRaceMask() const { return raceMask; }
		uint32 GetClassMask() const { return classMask; }

		// START_ZONE_LOCK_20261018 (StartZoneLock.h): the bot's race when the
		// start zone lock applies to it (TravelMgr::GetStartZoneLock), else 0.
		// Taken on the bot's own thread like everything else here.
		uint8 GetStartZoneLockRace() const { return startZoneLockRace; }
		uint8 GetStartZoneLockClass() const { return startZoneLockClass; }
		uint32 GetBotGuid() const { return botGuid; }
		void SetExhaustedCreaturePoints(creature_work::Memory const& memory, uint32 now, uint32 worldPartition)
		{
			creaturePoints = memory;
			creaturePointsAt = now;
			creaturePointsPartition = worldPartition;
		}
		bool HasExhaustedCreaturePoints() const { return creaturePoints.HasRecent(creaturePointsAt); }
		uint32 ExhaustedCreaturePointAge(creature_work::Point point) const
		{
			point.worldPartition = creaturePointsPartition;
			return creaturePoints.Age(point, creaturePointsAt);
		}

		// TRAVEL_GRAPH_REPAIR_20261031 (R3/R4): route safety context, decided on
		// the bot's own thread (autonomous, no real player master/leader, lowest
		// group level). The destination search only reads the copy.
		route_safety::Context const& GetRouteSafety() const { return routeSafety; }
		TaxiMask const& GetKnownTaxi() const { return knownTaxi; }

		// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119 (GroupTravelLevelGuard.h):
		// the level destination areas are judged at.
		// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: read from the RouteSafety
		// snapshot above (autonomous open-world contract, group floor level);
		// the bot's own level outside it. No roster walk of its own.
		uint32 GetAreaGateLevel() const { return group_travel_guard::AreaGateLevel(level, routeSafety.active, routeSafety.level); }
		bool IsAutonomousGroupTravel() const { return routeSafety.active; }

		bool HasFocusQuest() const {return !focusList.empty();}
		bool IsFocusQuest(uint32 questId) const { return focusList.find(questId) != focusList.end(); }

		bool GetBoolValue(const std::string& valueName) const {return boolValues.at(valueName);};
		bool GetBoolValue2(const std::string& valueName, const std::string& qualifier) const { return boolValues.at(valueName + "::" + qualifier); };
		uint8 GetUint8Value(const std::string& valueName) const { return uint8Values.at(valueName);};
		uint8 GetUint32Value(const std::string& valueName) const { return uint32Values.at(valueName); };

	private:
		WorldPosition position;
		Team team = TEAM_NONE;
		uint32 level = 0;
        uint32 identitySeed = 0;
		uint16 currentSkill[MAX_SKILL_TYPE] = {0};
		uint16 skillMax[MAX_SKILL_TYPE] = { 0 };
		uint8 groupSize = 0;
		uint32 money = 0;
		bool organic = false;
		uint32 raceMask = 0;
		uint32 classMask = 0;
		uint8 startZoneLockRace = 0;   // START_ZONE_LOCK_20261018
		uint8 startZoneLockClass = 0;
		uint32 botGuid = 0;
		creature_work::Memory creaturePoints;
		uint32 creaturePointsAt = 0;
		uint32 creaturePointsPartition = 0;
		route_safety::Context routeSafety;
		TaxiMask knownTaxi{}; // TRAVEL_GRAPH_REPAIR_20261031

		focusQuestTravelList focusList = {};

		std::unordered_map<std::string, bool> boolValues = 
		{
			{"should get money", false},
			{"should sell", false},
			{"can sell", false},
			{"should repair", false},
			{"can repair", false},
			{"should ah sell", false},
			{"can ah sell", false},
			{"can get mail", false },
			{"has strategy::rpg quest", false},
			{"can fight equal", false},
			{"can fight elite", false},
			{"can fight boss", false},
		};

		std::unordered_map<std::string, uint8> uint8Values =
		{
			{"free quest log slots", 0},
			{"durability",0},
		};

		std::unordered_map<std::string, uint32> uint32Values =
		{
			{"death count", 0},
		};
	};
	
	//A destination for a bot to travel to and do something.
	class TravelDestination : public WorldWpSquare
	{
	public:
		TravelDestination() {}

		//void AddPoint(WorldPosition* pos) { points.push_back(pos); }

		virtual std::string GetTitle() const { return "generic travel destination"; }

		uint32 GetExpireDelay() { return expireDelay; }
		uint32 GetCooldownDelay() { return cooldownDelay; }

		virtual bool IsIn(const WorldPosition& pos, float radius = 0) const { return OnMap(pos) && DistanceTo(pos) <= (radius ? radius : radiusMin); }
		float DistanceTo(const WorldPosition& pos) const { return sqrt(sqDistance(pos)); }

		float GetRadiusMin() { return radiusMin; }

		virtual bool IsPossible(const PlayerTravelInfo& info) const { return false; }
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const { return false; }

		virtual int32 GetEntry() const { return 0; }
		virtual TravelDestinationPurpose GetPurpose() const { return TravelDestinationPurpose::None; }

		virtual std::string GetShortName() const { return ""; };
	protected:
		void SetExpireFast() { expireDelay = 60000; } //1 minute
		void SetCooldownShort() { cooldownDelay = 1000; } //1 second
		void SetCooldownLong() { cooldownDelay = 300000; } //5 minutes
		virtual std::vector<std::string> GetTravelConditions() const { return {}; }

		virtual bool IsOut(const WorldPosition& pos, float radius = 0) const { return !OnMap(pos) || DistanceTo(pos) > (radius ? radius : radiusMax); }
	private:
		//bool OnMap(const WorldPosition& pos) const { return NearestPoint(pos)->getMapId() == pos.getMapId(); }

		//std::vector<WorldPosition*> points;
		float radiusMin = INTERACTION_DISTANCE;
		float radiusMax = sPlayerbotAIConfig.sightDistance;

		uint32 expireDelay = 300000; //5 minutes
		uint32 cooldownDelay = 60000; //1 minute
	};

	//A travel target that is always inactive and jumps to cooldown.
	class NullTravelDestination : public TravelDestination
	{
	public:
		NullTravelDestination() : TravelDestination() { SetCooldownLong(); };

		virtual std::string GetTitle() const override { return "no destination"; }
		
		virtual bool IsIn(const WorldPosition& pos, float radius = 0) const override { return true; }

		virtual std::string GetShortName() const override { return "idle"; };
	};

	class TemporaryTravelDestination : public TravelDestination
    {
    public:
        TemporaryTravelDestination(WorldPosition destination) : TravelDestination(), destination(destination) {};

        virtual std::string GetTitle() const override { return destination.print(); }

        virtual std::string GetShortName() const override { return "temp"; };

		WorldPosition* GetPosition() { return &destination; }
        void SetPosition(WorldPosition newDestination) { destination = newDestination; }
    private:
        WorldPosition destination;
    };

	// START_ZONE_LOCK_20261018 (return): the start position of one race/class
	// (playercreateinfo) as a travel destination, so a bot outside its start
	// area walks back through the normal travel target and the normal travel
	// movement. Owned by TravelMgr.cpp (one per race/class, created on first
	// use, never deleted), so a copy in a group member's target stays valid.
	class StartZoneReturnTravelDestination : public TravelDestination
	{
	public:
		StartZoneReturnTravelDestination(char const* areaName, WorldPosition position) : TravelDestination(), areaName(areaName), destination(position) { AddPoint(&destination); }
		StartZoneReturnTravelDestination(const StartZoneReturnTravelDestination&) = delete;
		StartZoneReturnTravelDestination& operator=(const StartZoneReturnTravelDestination&) = delete;

		virtual std::string GetTitle() const override { return std::string("my start area (") + (areaName ? areaName : "?") + ")"; }
		virtual std::string GetShortName() const override { return "start area"; };
		virtual bool IsPossible(const PlayerTravelInfo& info) const override { return true; }
		// Ended by TravelMgr::UpdateStartZoneReturn as soon as the bot is inside.
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override { return true; }

		WorldPosition* GetPosition() { return &destination; }
	private:
		char const* areaName;
		WorldPosition destination;
	};

	class EntryTravelDestination : public TravelDestination
	{
	public:
		EntryTravelDestination(TravelDestinationPurpose purpose, int32 entry) : TravelDestination(), purpose(purpose), entry(entry) { if (entry > 0) creatureInfo = sObjectMgr.GetCreatureTemplate(entry); else goInfo = sObjectMgr.GetGameObjectInfo(-1 * entry); }
		virtual int32 GetEntry() const override { return entry; }
		virtual GameObjectInfo const* GetGoInfo() const { return goInfo; }
		virtual CreatureInfo const* GetCreatureInfo() const { return creatureInfo; }
		virtual TravelDestinationPurpose GetPurpose() const override { return purpose; }
        bool HasNpcFlag(uint32 flag) const { if(GetCreatureInfo() && (GetCreatureInfo()->NpcFlags & flag)) return true; return false; }

		virtual std::string GetShortName() const override;
	private:
		CreatureInfo const* creatureInfo = nullptr;
		GameObjectInfo const* goInfo = nullptr;
		int32 entry = 0;
		TravelDestinationPurpose purpose = TravelDestinationPurpose::None;
	};

	//A travel target specifically related to a quest.
	class QuestTravelDestination : public EntryTravelDestination
	{
	public:
		QuestTravelDestination(TravelDestinationPurpose purpose, uint32 questId, int32 entry) : EntryTravelDestination(purpose, entry), questId(questId) { questTemplate = sObjectMgr.GetQuestTemplate(questId); };

		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override { return bot->IsActiveQuest(questId); }

		virtual std::string GetTitle() const override;

		virtual bool IsClassQuest() const { return questTemplate->GetRequiredClasses(); }
		virtual uint32 GetQuestId() const { return questId; }
	protected:
		virtual Quest const* GetQuestTemplate() const { return questTemplate; }
	private:
		uint32 questId;
		Quest const* questTemplate;
	};

	//A quest giver or taker.
	class QuestRelationTravelDestination : public QuestTravelDestination
	{
	public:
		QuestRelationTravelDestination(TravelDestinationPurpose purpose, uint32 questId, int32 entry) : QuestTravelDestination(purpose, questId, entry) {}

		virtual bool IsPossible(const PlayerTravelInfo& info) const override;
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override;
		virtual std::string GetTitle() const override;

		virtual uint8 GetRelation() const { return GetPurpose() == TravelDestinationPurpose::QuestTaker; }
	};

	//A quest objective (creature/gameobject to grind/loot)
	class QuestObjectiveTravelDestination : public QuestTravelDestination
	{
	public:
		QuestObjectiveTravelDestination(TravelDestinationPurpose purpose, uint32 questId, int32 entry) : QuestTravelDestination(purpose, questId, entry) { SetExpireFast(); ResolveRequiredItems(); };

		virtual bool IsPossible(const PlayerTravelInfo& info) const override;
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override;
		bool EvaluateActivity(Player* bot, const PlayerTravelInfo& info, bool ownStatusCheck,
			creature_work::Availability* observed = nullptr, bool ignoreLocalAvailability = false) const;
		virtual std::string GetTitle() const override;

		virtual uint8 GetObjective() const;
		// GO_REQ_ITEM_G2_20261024: the bot carries the lock key / the quest
		// spell item this gameobject objective needs (true if none needed).
		bool HasRequiredItems(Player* bot) const;
	private:
		// GO_REQ_ITEM_G2_20261024: filled once here, while the destinations are
		// built (single thread); read-only afterwards.
		void ResolveRequiredItems();
		std::vector<uint32> requiredKeyItems;
		std::vector<uint32> requiredSpellItems;
	};

	//A location with rpg target(s) based on race and level
	class RpgTravelDestination : public EntryTravelDestination
	{
	public:
		RpgTravelDestination(TravelDestinationPurpose purpose, uint32 /*id*/, int32 entry) : EntryTravelDestination(purpose, entry) {}

		virtual bool IsPossible(const PlayerTravelInfo& info) const override;
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override;
		virtual std::string GetTitle() const override;
	};

	//A location with zone
	class ZoneTravelDestination : public EntryTravelDestination
	{
	public:
		ZoneTravelDestination(TravelDestinationPurpose purpose, uint32 /*id*/, int32 entry) : EntryTravelDestination(purpose, entry) {
			SetExpireFast(); SetCooldownShort(); if (auto area = GetArea()) { title = area->area_name[0]; level = area->area_level; }
		}
	protected:
		virtual std::string GetZoneName() const { return title; }
		AreaTableEntry const* GetArea() const;
		int32 GetLevel() const { return level; }
	private:
		std::string title = "";
		int32 level = 0;
	};

	//A location with zone exploration target(s) 
	class ExploreTravelDestination : public ZoneTravelDestination
	{
	public:
		ExploreTravelDestination(TravelDestinationPurpose purpose, uint32 /*id*/, int32 entry) : ZoneTravelDestination(purpose, 0, entry) {}

		virtual bool IsPossible(const PlayerTravelInfo& info) const override;
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override;
		virtual std::string GetTitle() const override { return GetZoneName(); }
	};

	//A location with zone exploration target(s) 
	class GrindTravelDestination : public EntryTravelDestination
	{
	public:
		GrindTravelDestination(TravelDestinationPurpose purpose, uint32 /*id*/, int32 entry) : EntryTravelDestination(purpose, entry) {}

		virtual bool IsPossible(const PlayerTravelInfo& info) const override;
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override;
		virtual std::string GetTitle() const override;
	};

	//A location with a boss
	class BossTravelDestination : public EntryTravelDestination
	{
	public:
		BossTravelDestination(TravelDestinationPurpose purpose, uint32 /*id*/, int32 entry) : EntryTravelDestination(purpose, entry) { SetCooldownShort(); }

		virtual bool IsPossible(const PlayerTravelInfo& info) const override;
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override;
		virtual std::string GetTitle() const override;
	};

	//A location with a object that can be gathered
	class GatherTravelDestination : public EntryTravelDestination
	{
	public:
		GatherTravelDestination() : EntryTravelDestination(TravelDestinationPurpose::GatherFishing, 0) {}
		GatherTravelDestination(TravelDestinationPurpose purpose, uint32 /*id*/, int32 entry) : EntryTravelDestination(purpose, entry) {}

		virtual bool IsPossible(const PlayerTravelInfo& info) const override;
		virtual bool IsActive(Player* bot, const PlayerTravelInfo& info) const override;
		virtual std::string GetTitle() const override;
	};

	enum class TravelState : uint8
	{
		TRAVEL_STATE_IDLE = 0,
		TRAVEL_STATE_TRAVEL_PICK_UP_QUEST = 1,
		TRAVEL_STATE_WORK_PICK_UP_QUEST = 2,
		TRAVEL_STATE_TRAVEL_DO_QUEST = 3,
		TRAVEL_STATE_WORK_DO_QUEST = 4,
		TRAVEL_STATE_TRAVEL_HAND_IN_QUEST = 5,
		TRAVEL_STATE_WORK_HAND_IN_QUEST = 6,
		TRAVEL_STATE_TRAVEL_RPG = 7,
		TRAVEL_STATE_TRAVEL_EXPLORE = 8,
		MAX_TRAVEL_STATE
	};

	enum class TravelStatus : uint8
	{
		TRAVEL_STATUS_NONE = 0,
		TRAVEL_STATUS_PREPARE = 1,
		TRAVEL_STATUS_READY = 2,
		TRAVEL_STATUS_TRAVEL = 3,
		TRAVEL_STATUS_WORK = 4,
		TRAVEL_STATUS_COOLDOWN = 5,
		TRAVEL_STATUS_EXPIRED = 6,
		MAX_TRAVEL_STATUS
	};

	//Current target and location for the bot to travel to.
	//The flow is as follows:
	//PREPARE   (wait until no loot is near)
	//TRAVEL    (move towards target until close enough) (rpg and grind is disabled)
	//WORK      (grind/rpg until the target is no longer active) (rpg and grind is enabled on quest mobs)
	//COOLDOWN  (wait some time free to do what the bot wants)
	//EXPIRE    (if any of the above actions take too long pick a new target)
	class TravelTarget : AiObject
	{
	public:
		TravelTarget(PlayerbotAI* ai);
		TravelTarget(PlayerbotAI* ai, TravelDestination* tDestination1, WorldPosition* wPosition1) : AiObject(ai) { SetTarget(tDestination1, wPosition1); }
		~TravelTarget() = default;

		float Distance(Player* bot) const { WorldPosition pos(bot);  return wPosition->distance(pos); };
		TravelDestination* GetDestination() const { return tDestination; };
		WorldPosition* GetPosition() const { return wPosition; };

		// One quest objective replaced before it was finished. Not cleared by
		// combat. Cleared when it is resumed, completed, or blocked by recovery.
		void RememberObjective(TravelDestination* destination, WorldPosition* position)
		{
			rememberedObjective = destination;
			rememberedPosition = position;
		}
		void ClearRememberedObjective()
		{
			rememberedObjective = nullptr;
			rememberedPosition = nullptr;
		}
		TravelDestination* GetRememberedObjective() const { return rememberedObjective; }
		WorldPosition* GetRememberedPosition() const { return rememberedPosition; }
		std::string GetPosStr() const { return wPosition->to_string(); }

		int32 GetEntry() const { if (!tDestination) return 0; return tDestination->GetEntry(); }
		TravelStatus GetStatus() const { return m_status; }
		TravelState GetTravelState();
		GuidPosition GetGroupmember() { return groupMember; }

		bool IsGroupCopy() const { return groupMember; }
		void SetRelevance(uint32 rel) { relevance = rel; }
		uint32 GetRelevance() { return relevance; }


		bool IsForced() const { return forced; }
		bool IsPlayerTravelOrder() const { return forced && playerTravelOrder; }
		void SetPlayerTravelOrder(bool ordered) { playerTravelOrder = ordered; }

		bool IsConditionsActive(bool clear = false);
		bool IsDestinationActive(bool ownStatusCheck = false);

		// READY whose destination or conditions are already false, and which
		// CheckStatus has not been asked about. False for forced, empty,
		// TRAVEL, WORK and a still-valid READY. See ReadyTargetNeedsRelease.
		bool NeedsReadyRelease();

		// READY MoveTo will not start (free-move or a follower leash), or
		// TRAVEL whose move retries are spent and that block is still there.
		// See LeashedOwnTargetNeedsRelease.
		bool NeedsLeashedRelease();
		// Same predicate. On success: quest-travel unreachable, then COOLDOWN.
		bool ReleaseLeashedOwnTarget();

		// diagSource: TRAVEL_STEP_DIAG_20261015, names the caller in [TravelStatus] (focus bots only).
		void CheckStatus(char const* diagSource = "other");

        // TRAVEL_LIFECYCLE_20261122: native completion hook and CheckStatus.
        // Only an objectively finished quest objective, never a forced order
        // or PREPARE future; nearby members that still need it keep the work.
        bool ReleaseCompletedObjective(char const* source, uint32 completedQuestId = 0);

		bool IsActive();

		uint32 GetRetryCount(bool isMove) const { return isMove ? moveRetryCount : extendRetryCount; }
		int32 GetTimeLeft() const { return statusTime - GetExpiredTime(); }
		int32 GetExpiredTime() const { return WorldTimer::getMSTime() - startTime; }

		void SetRetry(bool isMove, uint32 newCount = 0)
		{
			if (isMove)
			{
				moveRetryCount = newCount;
				if (newCount == 0)
					moveAttemptDistance = -1.f;
			}
			else
				extendRetryCount = newCount;
		}
		// True when this failed move is closer than the previous one. The retry
		// count stays put; the caller increments only when this returns false.
		bool NoteMoveProgress(float distance)
		{
			if (!(distance >= 0.f))
				return false;
			if (moveAttemptDistance < 0.f || distance < moveAttemptDistance)
			{
				moveAttemptDistance = distance;
				return true;
			}
			return false;
		}
		bool IsMaxRetry(bool isMove) { return isMove ? (moveRetryCount > 10) : (extendRetryCount >= 5); }

		void SetTarget(TravelDestination* tDestination1, WorldPosition* wPosition1);
		
		void AddCondition(std::string condition) { travelConditions.push_back(condition); }
		void SetConditions(std::vector<std::string> conditions) { travelConditions = conditions; }
		std::vector<std::string> GetConditions() { return travelConditions; }
		// Named class-trainer trip. The stored condition is the trigger qualifier
		// "should travel named::trainer class" (ValueTrigger rewrites its name
		// before the event is built).
		bool IsClassTrainerTravel() const
		{
			for (auto const& condition : travelConditions)
			{
				if (condition.find("should travel named::trainer class") != std::string::npos)
					return true;
			}
			return false;
		}

		void SetStatus(TravelStatus status);
		void SetExpireIn(uint32 expireMs) { statusTime = GetExpiredTime() + expireMs; }
		void SetForced(bool forced1) { forced = forced1; }
		void SetGroupCopy(GuidPosition member) { groupMember = member; }

		void IncRetry(bool isMove) { if (isMove) moveRetryCount+=2; else extendRetryCount++; }
		void DecRetry(bool isMove) { if (isMove && moveRetryCount > 0) moveRetryCount--; else if (extendRetryCount > 0) extendRetryCount--; }

		void CopyTarget(TravelTarget* const target);

		// QUEST_TRAVEL_RECOVERY_20261016 (QuestTravelRecovery.h). The state lives
		// on the bot's persistent "travel target" object and is deliberately not
		// copied by CopyTarget, so it survives re-selection. Only the bot's own
		// update touches it.
		bool IsQuestTravelSuppressed(TravelDestination const* destination) const;
		bool IsQuestStepSuppressed(uint32 questId, quest_travel_recovery::Kind kind) const;
		// Returns true only when recovery memory actually recorded the failure.
		// TRAVEL_COOLDOWN_STUCK_FIX_20261121: callers use this to expire vs keep COOLDOWN.
		bool NoteQuestTravelFailure(quest_travel_recovery::Failure failure, char const* reason);
		bool IsTurnInSearchBackingOff() const;
		void NoteTurnInSearchFailed();
		void NoteTurnInSearchSelected() { questTravelRecovery.turnIn.OnTargetSelected(); }
		// TURNIN_BACKOFF_N2_20261025: this (organic, own) trip to a quest taker
		// ended without the hand-in and the bot is choosing something else.
		void NoteTakerMiss(TravelDestination const* newDestination);
		// TURNIN_BACKOFF_N2_20261025: was this taker missed before for its quest?
		bool HasTakerMiss(TravelDestination const* destination) const;
		// QUEST_TURNIN_RETRIP_20261027: same giver/taker picked again without the step done.
		void NoteQuestRetrip(bool sameDestination = true);

		// TRAVEL_WORK_RECOVERY_20261018 (TravelWorkRecovery.h). Same lifetime
		// rules as above: kept on the persistent travel target, not copied.
		bool IsWorkSuppressed(TravelDestination const* destination) const;
		uint32 GetWorkSuppressRemainingMs(TravelDestination const* destination) const;
		uint8 GetWorkFailures(TravelDestination const* destination) const;
		// The bot's own travel-target NPC was too crowded during WORK (F6):
		// counts as a failed WORK and ends it with a cooldown.
		void NoteWorkCrowded();
		// Sum of incomplete/complete quest item counts plus gameobject
		// objective credits. No allocations. Called when a trip starts, when
		// WORK ends, and when a quest object is actually looted.
		uint32 QuestGatherProgress() const;
		// Count of the quest objective this target is working, 0 otherwise.
		uint32 QuestObjectiveCount() const;
		// GROUP_OBJECTIVE_PROGRESS_20261121: that objective's counter per near
		// group member holding the quest (the bot included); empty otherwise.
		group_objective_progress::Snapshot QuestObjectiveSnapshot() const;
		// StoreLoot / a quest goober use found a real gather increase.
		// Wakes the travel check. CheckStatus still requires the count.
		void NoteQuestGatherLoot() { questGathered = true; }
		bool HasQuestGatherLoot() const { return questGathered; }
		// GO_DRY_VISIT_G1_20261024: an organic bot on its own quest gameobject
		// work started a GO use / open / quest item use (time kept for the
		// dry-visit grace), or the server sent a quest credit for it (the
		// delayed goober / cast-time credit). Both no-ops otherwise.
		void NoteQuestGoInteraction();
		void NoteQuestGoCredit();
		bool QuestGoInteractionActive() const;
		// Last false travel condition (always kept since 20261018, for debug stuck).
		std::string const& GetLastFailedCondition() const { return diagFailedCondition; }

		// Organic TESTBOT (TestbotOrganicProgression create account) on its own
		// trip: not a group copy, not forced, no real player master. The account
		// check is cached once per target object. OrganicQuestCycle.h rules apply
		// only then; RNDBOT and every other bot keep the old behaviour.
		bool IsOrganicOwnTrip() const;
		// QUESTTAKER_WORK_FOCUS_20261122 (QuestTakerWorkFocus.h): WORK at a
		// QuestTaker destination on the bot's own trip (not a group copy, not
		// forced, no real player master).
		bool IsOwnQuestTakerWork() const;
		// The destination npc (or quest GO) next to the bot when a quest can be
		// turned in there now, in the range and sight QuestAction::ProcessQuests
		// requires; else nullptr. Cheap status gate first, one small-radius
		// lookup by entry only after that.
		WorldObject* OwnTakerTurnInObject();
		// After one "turn in at travel taker" attempt: a hand-in checks the
		// status at once; MAX_TURNIN_FAILURES failures hand the trip to the
		// quest travel recovery and COOLDOWN.
		void NoteTakerTurnInAttempt(bool handedIn);
		// QUESTITEM_TAKER_20261122 (QuestTakerWorkFocus.h part A): the taker
		// next to the bot is a corpse a carried quest item wakes (link data in
		// QuestValues.h). Activate: taker and item are set. Recover: the bot
		// cannot wake it (no item, or the uses are spent). Every taker without
		// such a link stops at one hash lookup.
		questtaker_work::ActivationStep OwnTakerActivation(Creature** taker, uint32* itemId);
		void NoteTakerActivationAttempt();
		// Recover: the normal quest travel recovery and COOLDOWN.
		void RecoverTakerActivation();
		// QUEST_OBJECTIVE_WORK_20261024 (R2): own kill/collect objective of an organic bot.
		// GO_WORK_FOCUS_G4_20261024: quest gameobject objectives included.
		bool IsOrganicOwnObjective() const;
		bool GenericBotCreatureWorkFixApplies(TravelDestination const* destination) const;
		uint32 ExhaustedCreaturePointAge(TravelDestination const* destination, WorldPosition const* point, uint32 now) const;
		void SnapshotExhaustedCreaturePoints(PlayerTravelInfo& info) const;
		bool WasCreatureSpotEmpty() const { return creatureWork.availability == creature_work::Availability::Empty; }
		// QUEST_DRY_VISIT_20261024 (R3): a free creature of the objective entry was seen in this WORK.
		void NoteWorkSawFreeTarget() { workSawFreeTarget = true; }
		// QUEST_OBJECTIVE_WORK_20261024 (R2): the objective point before the last refresh.
		WorldPosition* GetPreviousObjectivePoint() const { return previousObjectivePoint; }
		void SetPreviousObjectivePoint(WorldPosition* point) { previousObjectivePoint = point; }

		// FACILITY_VISIT_20261030 (FacilityVisit.h): trainer / auctioneer /
		// mailbox / vendor / repair trip of any bot. Focus = this trip in WORK,
		// own target, no real player master, not forced, not a group copy.
		facility_visit::Kind FacilityKind() const;
		bool FacilityFocusApplies() const;
		void NoteFacilityCheck(facility_visit::Check check, std::string const& detail, uint32 dropped);
		void NoteFacilityAction(std::string const& action, bool success);

		// EXPLORATION_AT_GENERIC_20261106 (ExplorationAtGeneric.h): the TRAVEL
		// budget of an organic own trip does not run while the bot is outside
		// the non-combat engine (combat, dead, reaction). Begin/End are called
		// from PlayerbotAI::ChangeEngine; CheckStatus applies a running pause.
		void BeginTravelPause();
		void EndTravelPause();
		// EXPLORATION_AT_GENERIC_20261106: move point of an areatrigger
		// destination: nearest walkable navmesh point inside the trigger volume
		// (cached per point), else the trigger centre. Other destinations: the
		// travel point itself.
		WorldPosition ExplorationApproachPoint();
		// EXPLORATION_AT_GENERIC_20261106: bot stands in the volume of this
		// areatrigger destination (false for every other destination).
		bool InExplorationTriggerVolume() const;
	private:
		void ApplyTravelPause(); // EXPLORATION_AT_GENERIC_20261106
		uint32 travelPauseStartMs = 0;   // EXPLORATION_AT_GENERIC_20261106: 0 = not paused
		uint32 travelPausedTotalMs = 0;  // EXPLORATION_AT_GENERIC_20261106: credited this trip
		WorldPosition const* atApproachKey = nullptr; // EXPLORATION_AT_GENERIC_20261106
		WorldPosition atApproachPoint;                // EXPLORATION_AT_GENERIC_20261106
		uint32 atApproachRetryMs = 0;                 // EXPLORATION_AT_GENERIC_20261106: last failed lookup
		void EndFacilityVisit(TravelStatus newStatus);
		facility_visit::VisitState facilityVisit;
		// QUEST_STEP_NO_COOLDOWN_20261024 (R1)
		organic_quest::StepKind GetStepKind() const;
		bool QuestStepSucceeded() const;
		// QUEST_OBJECTIVE_WORK_20261024 (R2): WORK window, longer for an organic own objective.
		uint32 WorkExpireDelay() const;
		static bool GetQuestTravelKey(TravelDestination const* destination, quest_travel_recovery::Key& key);
		static uint64 GetWorkKey(TravelDestination const* destination);
		travel_work_recovery::Progress GetWorkProgress() const;
		void NoteWorkEnd(travel_work_recovery::WorkEnd end);
		// EXPLORATION_QUEST_TRAVEL_FIX_20261106: fire CMSG_AREATRIGGER at explore objectives.
		void TryFireExplorationQuestAreaTrigger();
		// TRAVEL_DEADLOCK_RECOVERY_20261024: a non-quest destination that failed as a
		// route goes into the work memory (AiPlayerbot.TravelDeadlockRecovery).
		bool NoteNonQuestRouteFailure(char const* reason);
		bool IsOwnQuestGameObjectWork() const;
		// GO_SAME_OBJECTIVE_G3_20261024: nearest ready spawn of this destination
		// within organic_quest::GATHER_NEXT_SPAWN_RANGE, or nullptr.
		WorldPosition* FindNearestReadyGatherPoint() const;
		bool QuestObjectiveStillShort() const;
		void NoteQuestTravelArrival();
		uint32 GetMaxTravelTime() const { return (1000.0 * Distance(bot)) / bot->GetSpeed(MOVE_RUN); }

		TravelStatus m_status = TravelStatus::TRAVEL_STATUS_NONE;

		uint32 startTime = WorldTimer::getMSTime();
		uint32 statusTime = 0;

		bool forced = false;
		bool playerTravelOrder = false; // Explicit player-issued go travel.
		bool visitor = true;
		bool questGathered = false;   // a quest gather landed on this trip
		// QUEST_CYCLE_20261022: that objective's counter when WORK began.
		// GROUP_OBJECTIVE_PROGRESS_20261121: per near group member, never summed.
		group_objective_progress::Snapshot objectiveAtWork;

		uint32 extendRetryCount = 0;
		uint32 moveRetryCount = 0;
		uint8 takerTurnInFailures = 0; // QUESTTAKER_WORK_FOCUS_20261122: per WORK, reset in SetStatus(WORK)
		uint8 takerActivationAttempts = 0; // QUESTITEM_TAKER_20261122: per WORK, reset in SetStatus(WORK)
		float moveAttemptDistance = -1.f;

		TravelDestination* tDestination = nullptr;
		TravelDestination* rememberedObjective = nullptr;
		WorldPosition* rememberedPosition = nullptr;
		std::vector<std::string> travelConditions = {};
		std::string diagFailedCondition; // TRAVEL_STEP_DIAG_20261015: last false condition, focus bots only
		WorldPosition* wPosition = nullptr;
		GuidPosition groupMember;
		uint32 relevance = 0;
		quest_travel_recovery::State questTravelRecovery;
		float travelStartDistance = 0.0f; // set when TRAVEL starts, for the stalled-trip check
		travel_progress::Tracker travelProgress; // TRAVEL_PROGRESS_20261122: progress of the running TRAVEL budget
		void SampleTravelProgress(); // TRAVEL_PROGRESS_20261122
		travel_work_recovery::State workRecovery; // TRAVEL_WORK_RECOVERY_20261018
		// START_ZONE_LOCK_20261018: the target point last found inside the
		// start area, so CheckStatus does one area lookup per point, not one per tick.
		WorldPosition const* startZoneVerifiedPos = nullptr;
		mutable int8 organicAccount = -1;              // -1 unknown, 0 no, 1 organic (cached account check)
		bool workSawFreeTarget = false;                // QUEST_DRY_VISIT_20261024 (R3)
		creature_work::Observation creatureWork;
		creature_work::Memory exhaustedCreaturePoints;
		ObjectGuid creatureWorkWitness;
		bool observedCreatureWork = false;
		bool CheckCreatureWork(bool& active, char const*& endReason);
		bool OwnCreatureWorkContext() const;
		WorldPosition* previousObjectivePoint = nullptr; // QUEST_OBJECTIVE_WORK_20261024 (R2)
		uint32 lastQuestGoInteractionMs = 0;           // GO_DRY_VISIT_G1_20261024: 0 = none
	};

	//General container for all travel destinations.
	class TravelMgr
	{
	public:
		TravelMgr() {};
        ~TravelMgr() { Clear(); };
		void LoadQuestTravelTable();

		// QUEST_GO_TRAVEL_20261021: map thread publishes which quest gameobjects
		// are down. Travel search reads that snapshot and does not walk to them.
		void PublishQuestGameObjectAvailability(Map* map);
		bool QuestGameObjectPointReady(WorldPosition* position, int32 entry, uint32 purpose, Map* map) const;
		// One spawn, not the whole entry. Other spawns stay selectable.
		void MarkQuestGameObjectDown(WorldPosition* position, uint32 seconds);

		void GetPopulatedGrids();
		void GetPopulatedGrids(uint32 mapId);

		uint32 GetFishZone(const AsyncGuidPosition& pos) const;

		void LoadFishLocations();
		void GetFishLocations();
		void GetFishLocations(uint32 mapId);
		void SaveFishLocations();

		WorldPosition* GetFishSpot(WorldPosition start, bool onlyNearestGrid = false);

		EntryDestinationMap GetExploreLocs() const { return destinationMap.at(TravelDestinationPurpose::Explore); };
		void SetMobAvoidArea();

		DestinationList GetDestinations(const PlayerTravelInfo& info, uint32 purposeFlag = (uint32)TravelDestinationPurpose::None, const std::vector<int32>& entries = {}, bool onlyPossible = true, float maxDistance = 10000.0f) const;
		//The destinations of one quest for one purpose (QuestGiver, QuestTaker or one QuestObjective), nullptr when there are none.
		//A direct lookup; nothing is filtered.
		const DestinationList* GetQuestDestinations(TravelDestinationPurpose purpose, uint32 questId) const;
		// TEMPLATE_RANGE_C1_20261025: quest destinations that only exist because of
		// templates above the legacy RNDBOT range. Organic TESTBOTs only.
		const DestinationList* GetOrganicOnlyQuestDestinations(TravelDestinationPurpose purpose, uint32 questId) const;
		// QUEST_ACCEPT_LEVEL_M3_20261025: organic quest pickup uses the same level
		// rules as the objective destinations. Built once in LoadQuestTravelTable,
		// read-only afterwards. True = an organic bot should not accept it yet.
		bool IsOrganicPickupLevelBlocked(uint32 questId, uint32 botLevel, bool canFightElite) const;
		// Easiest creature max level of the hardest objective (0 = none / not limited).
		uint32 GetQuestObjectiveCreatureLevel(uint32 questId) const;
		// Bot-side wrapper: organic TESTBOT without a real player master only.
		// Quests already in the log are never reported (never dropped by this).
		static bool OrganicPickupBlockedForBot(Player* bot, uint32 questId);
		// QUEST_SCRIPT_ITEM_SOURCE_20261108 (QuestScriptItemSource.h): true when an
		// item objective of this quest has no proven source for this kind of bot
		// (no quest objective destination, not the quest's own source item, not
		// carried). False until the travel table is loaded.
		bool QuestItemSourceMissing(Quest const* quest, bool organic, Player* bot = nullptr) const;
		// Bot-side wrapper for pick-ups (accept, rpg start quest): TESTBOTs and
		// RNDBOTs without a real player master. Quests in the log are never reported.
		static bool ItemSourceMissingForBot(Player* bot, uint32 questId);
		void GetPartitionsLock(bool getLock = true);
		// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119: useGroupGate false judges at
		// the bot's own level (escape searches); true at GetAreaGateLevel().
		static bool IsLocationLevelValid(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag = (uint32)TravelDestinationPurpose::None, bool useGroupGate = true);
		// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2 (GroupTravelLevelGuard.h):
		// the escape decision of GetPartitions, and the adoption verdict that
		// uses the same level and escape destination predicates as the search.
		static bool IsEscapeSearch(const PlayerTravelInfo& info, const WorldPosition& center);
		// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P3: groupCopy restores the
		// destination safety check for group copies outside an escape.
		static bool IsDestinationAdoptable(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag, const WorldPosition& center, bool groupCopy = false);
		PartitionedTravelList GetPartitions(const WorldPosition& center, const std::vector<uint32>& distancePartitions, const PlayerTravelInfo& info, uint32 purposeFlag = (uint32)TravelDestinationPurpose::None, const std::vector<int32>& entries = {}, bool onlyPossible = true, float maxDistance = 10000.0f) const;
		static void ShuffleTravelPoints(std::vector<TravelPoint>& points);

		void SetNullTravelTarget(TravelTarget* target) const;

		void LoadMapTransfers();
		std::vector<std::pair<WorldPosition, float>> sqMapTransDistances(const WorldPosition& start, uint32 endMapId) const;
		float MapTransDistance(const WorldPosition& start, const WorldPosition& end, bool toMap = false) const;

		void AddBadMmap(uint32 mapId, int x, int y) { badMmap.push_back(std::make_tuple(mapId, x, y)); }
		bool IsBadMmap(uint32 mapId, int x, int y) const { return std::find(badMmap.begin(), badMmap.end(), std::make_tuple(mapId, x, y)) != badMmap.end(); }

		// AREA_LEVEL_CACHE_FIX_20261030 (AreaLevelCache.h): read-only after
		// LoadAreaLevels; safe from the destination search threads.
		int32 GetAreaLevel(uint32 area_id);
		void LoadAreaLevels();

		//Native level guard (TravelLevelGuard.h): is this position in a place clearly above the bot's level?
		//Uses the area level where the area resolves and the hostile spawn levels around the position where it does not.
		//False when no level is known. Safe from the destination search threads.
		static bool IsLocationClearlyTooHigh(const WorldPosition& position, uint32 botLevel);

		// START_ZONE_LOCK_20261018 (StartZoneLock.h).
		// The bot's race when the start zone lock applies to it right now, else 0:
		// organic bot, below AiPlayerbot.StartZoneLockMaxLevel, no real player as
		// master or in the group, no "focus travel", not on a taxi or teleport,
		// not in a battleground, not moved by a GM this session (GM exception
		// in UpdateStartZoneReturn), start area of its race verified. Wherever
		// the bot is: its distance and zone do not matter (return logic below).
		// Bot thread only.
		static uint8 GetStartZoneLock(Player* bot);
		// START_ZONE_LOCK_20261018 (return): brings a locked bot that is outside
		// its start area back; see StartZoneLock.h (ReturnState) for the steps.
		// Once per PlayerbotAI::UpdateAI, O(1) until a check is due (every
		// RETURN_CHECK_MS, only for bots below the lock level).
		// START_ZONE_LOCK_20261018 (GM exception): the first check of a session
		// remembers the bot's recall position; when it changes later a GM
		// command moved the bot (.summon, .tele name, .recall, .tele group,
		// .groupgo all save it), and lock and return are off until logout,
		// logged once as event=return_suspended reason=external_teleport.
		static void UpdateStartZoneReturn(PlayerbotAI* ai);
		// Is the position inside the racial start area of race/class? areaId gets the
		// resolved area (0 when not looked up or unresolved). Safe from the destination search threads.
		static bool IsInStartArea(uint8 race, uint8 cls, const WorldPosition& position, uint32* areaId = nullptr);
		// Rate limited [StartZoneLock] line (once a minute per bot and kind).
		static void LogStartZoneRefusal(uint32 botGuid, char const* botName, uint32 botLevel, uint8 race, char const* kind,
			TravelDestination const* destination, uint32 purposeFlag, int32 entry, const WorldPosition& position, uint32 areaId);
		// EARLY_TESTBOT_UNBLOCK_20261022: rate limited [EarlyQuestDiag] line
		// (LOG_BOT_DIAG; once per 5 minutes per bot, event and quest/entry).
		// Callers only use it for organic TESTBOTs. Events:
		//   no_taker_destination      a finished quest whose taker has no travel destination with a loaded point
		//                             (destinations without a usable point: the existing PARTPROBE line)
		//   rpg_turnin_crowd_bypass   a crowded npc was kept as rpg target because the bot can hand in there
		static void LogEarlyQuestDiag(Player* bot, char const* event, uint32 questId, int32 entry, uint32 count);
		// QUEST_TURNIN_DIAG_20261027
		static void LogQuestTurnInDiag(Player* bot, char const* event, uint32 questId, int32 entry, bool taker,
			uint32 travelStatus, float distance, uint32 failures, uint32 suppressions, uint32 suppressSec);
		// ORGANIC_DIAG_M6_20261025: AiPlayerbot.OrganicQuestDiag and an organic TESTBOT.
		static bool OrganicDiagEnabled(Player* bot);
		// Throttled per bot/kind/subject; no-op unless OrganicDiagEnabled.
		static void LogOrganicDiag(Player* bot, organic_diag::Kind kind, uint32 subject, char const* detail);
		void LoadMobLevelGrid();
		//Median level of the hostile spawns around the position, 0 when unknown.
		uint32 GetMobLevel(const WorldPosition& position) const { return mobLevelGrid.GetLevel(position.getMapId(), position.getX(), position.getY()); }
		// TRAVEL_GRAPH_REPAIR_20261031 (RouteSafety.h): team-view danger grid,
		// filled by LoadMobLevelGrid, read-only afterwards.
		route_safety::DangerGrid const& GetRouteDangerGrid() const { return routeDangerGrid; }
		// D: a hostile guard of level >= level + GuardMargin within
		// GraveyardTrapRadius of this point (team view of the bot).
		bool IsGraveyardTrap(uint32 mapId, float x, float y, Team team, uint32 level, bool includeMobs = false) const;
		// D: a spirit healer spawn within radius (a graveyard the ghost can revive at).
		bool HasSpiritHealerNear(uint32 mapId, float x, float y, float radius) const;
		// Spawn that only exists while a (currently inactive) game event runs
		// (game_event_creature.event > 0): no route danger, no coverage anchor.
		bool IsEventOnlySpawn(uint32 guid) const { return eventOnlyCreatureGuids.count(guid) != 0; }
	private:
		void Clear();
		void SetMobAvoidAreaMap(uint32 mapId);

		void SetNullTravelTarget(Player* player) const;
		void AddMapTransfer(WorldPosition start, WorldPosition end, float portalDistance = 0.1f, bool makeShortcuts = true);

		template<class T>
		T* AddDestination(const int32 entry, const TravelDestinationPurpose purpose, const uint32 questId = 0) {
			uint32 id = questId ? questId : entry;

			if (questId)
			{
				if (destinationMap[purpose].find(questId) != destinationMap[purpose].end())
					for(auto& dest : destinationMap[purpose][questId])
						if(dest->GetEntry() == entry)
							return (T*)dest;
			}
			else
			{
				if (destinationMap[purpose].find(entry) != destinationMap[purpose].end())
					for (auto& dest : destinationMap[purpose][entry])
						return (T*)destinationMap[purpose][entry].front();
			}

			destinationMap[purpose][id].push_back(new T(purpose, questId, entry));

			return (T*)destinationMap[purpose][id].back();
		}

		// TEMPLATE_RANGE_C1_20261025: same lookup as AddDestination, but in the
		// organic-only map. destinationMap (all bots) is never touched by it.
		template<class T>
		T* AddOrganicOnlyDestination(const int32 entry, const TravelDestinationPurpose purpose, const uint32 questId = 0) {
			uint32 id = questId ? questId : entry;

			auto& entries = organicOnlyDestinationMap[purpose];
			auto found = entries.find(id);
			if (found != entries.end())
				for (auto& dest : found->second)
					if (!questId || dest->GetEntry() == entry)
						return (T*)dest;

			entries[id].push_back(new T(purpose, questId, entry));

			return (T*)entries[id].back();
		}

		bool populatedGrids[1024][64][64] = { false };

		NullTravelDestination* nullTravelDestination = new NullTravelDestination();
		WorldPosition* nullWorldPosition = new WorldPosition();
		PurposeDestinationMap destinationMap;
		// TEMPLATE_RANGE_C1_20261025: destinations from templates above the legacy
		// RNDBOT range, kept apart so destinationMap stays exactly as before.
		PurposeDestinationMap organicOnlyDestinationMap;

		// QUEST_ACCEPT_LEVEL_M3_20261025: per quest, from both destination maps.
		struct QuestObjectiveLevel
		{
			uint32 hardestCreatureLevel = 0; // max over objectives of the easiest creature
			bool eliteOnly = false;          // some objective has only elite creatures
		};
		void BuildQuestObjectiveLevelTable();
		std::shared_ptr<const std::unordered_map<uint32, QuestObjectiveLevel>> questObjectiveLevels;

		std::unordered_map<uint64, AsyncGuidPosition> pointsMap;

		GatherTravelDestination fishMap;
		std::list<AsyncGuidPosition> fishPoints;
		// AREA_LEVEL_CACHE_FIX_20261030: written once by LoadAreaLevels at
		// startup (before any destination search), read-only afterwards.
		std::unordered_map<uint32, int32> areaLevels;
		std::atomic<bool> areaLevelsLoaded{ false };
		std::unordered_map<uint32, int32> ScanAreaCreatureLevels(const std::vector<uint32>& areaIds) const;
		MobLevelGrid mobLevelGrid;
		route_safety::DangerGrid routeDangerGrid; // TRAVEL_GRAPH_REPAIR_20261031
		std::unordered_map<uint32, std::vector<std::pair<float, float>>> spiritHealerSpawns; // TRAVEL_GRAPH_REPAIR_20261031 (D)
		std::unordered_set<uint32> eventOnlyCreatureGuids; // TRAVEL_GRAPH_REPAIR_20261031

		std::mutex getDestinationMutex;
		std::condition_variable getDestinationVar;
		uint8 availableDestinationWorkers = 5;

		std::vector<std::tuple<uint32, int, int>> badMmap;

		std::unordered_map<std::pair<uint32, uint32>, std::vector<MapTransfer>, boost::hash<std::pair<uint32, uint32>>> mapTransfersMap;

	private:
		// QUEST_GO_TRAVEL_20261021
		struct QuestGoSpawn
		{
			uint32 mapId = 0;
			uint32 entry = 0;
			uint32 dbGuid = 0;
			float x = 0.0f;
			float y = 0.0f;
		};

		void NoteQuestGameObjectSpawn(uint32 mapId, uint32 entry, uint32 dbGuid, float x, float y);
		bool ObserveQuestGameObject(GuidPosition const& guid, Map* map, time_t now) const;

		std::vector<QuestGoSpawn> m_questGoSpawns;
		std::unordered_set<uint32> m_questGoSpawnGuids;
		mutable std::unordered_map<uint32, time_t> m_questGoDownUntil;
		mutable std::unordered_map<uint32, time_t> m_questGoPublishAt;
		mutable std::mutex m_questGoMutex;
	};
}

#define sTravelMgr MaNGOS::Singleton<TravelMgr>::Instance()

