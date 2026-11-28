#pragma once
#include "PlayerbotMgr.h"
#include <atomic>
#include "PlayerbotAIBase.h"
#include "strategy/AiObjectContext.h"
#include "strategy/ReactionEngine.h"
#include "strategy/ExternalEventHelper.h"
#include "ChatFilter.h"
#include "PlayerbotSecurity.h"
#include "PlayerbotTextMgr.h"
#include "BotState.h"
#include "PlayerTalentSpec.h"
#include <stack>
#include "strategy/IterateItemsMask.h"
#include "RandomPlayerbotMgr.h"
#include "LlmBehaviorDirector.h"
#include "NavUnstuck.h" // NAV_UNSTUCK_20261015
#include "StartZoneLock.h" // START_ZONE_LOCK_20261018 (return)
#include "BotYell.h" // NO_BOT_YELL_20261018
#include "LavaRingFix.h" // LAVA_RING_FIX_20261028
#include "TravelGraphFallback.h"
#include "GroupTravelShare.h" // GROUP_TRAVEL_SHARE_20261127
#include "ExplorationAtGeneric.h" // EXPLORATION_AT_GENERIC_20261106

#include "playerbot/BotSlots.h"
class Player;
class Pet; // WARLOCK_PET_AUTOCAST_FIX_20261120
class PlayerbotMgr;
class ChatHandler;

using namespace ai;

bool IsAlliance(uint8 race);

class PlayerbotChatHandler: protected ChatHandler
{
public:
    explicit PlayerbotChatHandler(Player* pMasterPlayer) : ChatHandler(pMasterPlayer->GetSession()) {}
    void sysmessage(std::string str) { SendSysMessage(str.c_str()); }
    uint32 extractQuestId(std::string str);
    uint32 extractCreatureId(std::string str)
    {
        char* source = &str[0];
        uint32 id = 0;
        return !str.empty() && ExtractUint32KeyFromLink(&source, "Hcreature_entry", id) ? id : 0;
    }
    uint32 extractSpellId(std::string str)
    {
        char* source = (char*)str.c_str();
        return ExtractSpellIdFromLink(&source);
    }
};

class ChannelAcces
{
public:    
    struct PlayerInfo
    {
        ObjectGuid player;
        uint8 flags;       
    };

    typedef std::map<ObjectGuid, PlayerInfo> PlayerList;

    bool IsOn(ObjectGuid who) const { return m_players.find(who) != m_players.end(); }    
    std::string                 m_name;
    std::string                 m_password;
    ObjectGuid                  m_ownerGuid;
    PlayerList                  m_players;
    GuidSet                     m_banned;
    const ChatChannelsEntry* m_entry = nullptr;
    bool                        m_announcements = false;
    bool                        m_moderation = false;
    uint8                       m_flags = 0x00;
    // Custom features:
    bool                        m_static = false;
    bool                        m_realmzone = false;
};

namespace ai
{
    class WorldPosition;
    class GuidPosition;
    class IterateItemsVisitor;
    class FindItemVisitor;

	class MinValueCalculator {
	public:
		MinValueCalculator(float def = 0.0f) {
			param = NULL;
			minValue = def;
		}

	public:
		void probe(float value, void* p) {
			if (!param || minValue >= value) {
				minValue = value;
				param = p;
			}
		}

	public:
		void* param;
		float minValue;
	};
};

enum ImportantAreaId
{
    CITY = 3459
};

enum ChatChannelId
{
    GENERAL = 1,
    TRADE = 2,
    LOCAL_DEFENSE = 22,
    WORLD_DEFENSE = 23,
#ifdef MANGOSBOT_ZERO
    //Yes, for 1.12 it is 24
    LOOKING_FOR_GROUP = 24,
#else
    LOOKING_FOR_GROUP = 26,
#endif
    GUILD_RECRUITMENT = 25,
};

enum ChatChannelSource
{
    SRC_GUILD,
    SRC_WORLD,
    SRC_GENERAL,
    SRC_TRADE,
    SRC_LOOKING_FOR_GROUP,
    SRC_LOCAL_DEFENSE,
    SRC_WORLD_DEFENSE,
    SRC_GUILD_RECRUITMENT,

    SRC_SAY,
    SRC_WHISPER,
    SRC_EMOTE,
    SRC_TEXT_EMOTE,
    SRC_YELL,

    SRC_PARTY,
    SRC_RAID,

    SRC_UNDEFINED
};

enum HealingItemDisplayId
{
   HEALTHSTONE_DISPLAYID = 8026,
   MAJOR_HEALING_POTION = 24152,
   WHIPPER_ROOT_TUBER = 21974,
   NIGHT_DRAGON_BREATH = 21975,
   LIMITED_INVULNERABILITY_POTION = 24213,
   GREATER_DREAMLESS_SLEEP_POTION = 17403,
   SUPERIOR_HEALING_POTION = 15714,
   CRYSTAL_RESTORE = 2516,
   DREAMLESS_SLEEP_POTION = 17403,
   GREATER_HEALING_POTION = 15713,
   HEALING_POTION = 15712,
   LESSER_HEALING_POTION = 15711,
   DISCOLORED_HEALING_POTION = 15736,
   MINOR_HEALING_POTION = 15710,
   VOLATILE_HEALING_POTION = 24212,
   SUPER_HEALING_POTION = 37807,
   CRYSTAL_HEALING_POTION = 47132,
   FEL_REGENERATION_POTION = 37864,
   MAJOR_DREAMLESS_SLEEP_POTION = 37845,
};

enum RoguePoisonDisplayId
{
   DEADLY_POISON_DISPLAYID = 13707,
   CRIPPLING_POISON_DISPLAYID = 13708,
   CRIPPLING_POISON_DISPLAYID_II = 2947,
   MIND_POISON_DISPLAYID = 13709,
   INSTANT_POISON_DISPLAYID = 13710,
#ifdef MANGOSBOT_ZERO
   WOUND_POISON_DISPLAYID = 13708
#else
   WOUND_POISON_DISPLAYID = 37278
#endif
};

enum SharpeningStoneDisplayId
{
   ROUGH_SHARPENING_DISPLAYID = 24673,
   COARSE_SHARPENING_DISPLAYID = 24674,
   HEAVY_SHARPENING_DISPLAYID = 24675,
   SOLID_SHARPENING_DISPLAYID = 24676,
   DENSE_SHARPENING_DISPLAYID = 24677,
   CONSECRATED_SHARPENING_DISPLAYID = 24674,    // will not be used because bot can not know if it will face undead targets
   ELEMENTAL_SHARPENING_DISPLAYID = 21072,
   FEL_SHARPENING_DISPLAYID = 39192,
   ADAMANTITE_SHARPENING_DISPLAYID = 39193,
};

enum WeightStoneDisplayId
{
   ROUGH_WEIGHTSTONE_DISPLAYID = 24683,
   COARSE_WEIGHTSTONE_DISPLAYID = 24684,
   HEAVY_WEIGHTSTONE_DISPLAYID = 24685,
   SOLID_WEIGHTSTONE_DISPLAYID = 24686,
   DENSE_WEIGHTSTONE_DISPLAYID = 24687,
   FEL_WEIGHTSTONE_DISPLAYID = 39548,
   ADAMANTITE_WEIGHTSTONE_DISPLAYID = 39549,
};

#ifdef MANGOSBOT_ZERO
// m_zero
enum WizardOilDisplayId
{
    MINOR_WIZARD_OIL = 33194,
    LESSER_WIZARD_OIL = 33450,
    BRILLIANT_WIZARD_OIL = 33452,
    WIZARD_OIL = 33451,
    SUPERIOR_WIZARD_OIL = 47904,
    /// Blessed Wizard Oil = 26865,//scourge inv
};
// m_zero
enum ManaOilDisplayId
{
    MINOR_MANA_OIL = 33453,
    LESSER_MANA_OIL = 33454,
    BRILLIANT_MANA_OIL = 33455,
    SUPERIOR_MANA_OIL = 36862,
};
#else
enum WizardOilDisplayId
{
   MINOR_WIZARD_OIL     = 9731,
   LESSER_WIZARD_OIL    = 47903,
   BRILLIANT_WIZARD_OIL = 47901,
   WIZARD_OIL           = 47905,
   SUPERIOR_WIZARD_OIL  = 47904,
  /// Blessed Wizard Oil = 26865,//scourge inv
};

enum ManaOilDisplayId
{
   MINOR_MANA_OIL       = 34492,
   LESSER_MANA_OIL      = 47902,
   BRILLIANT_MANA_OIL   = 41488,
   SUPERIOR_MANA_OIL    = 36862,
};
#endif

enum ShieldWardDisplayId
{
   LESSER_WARD_OFSHIELDING = 38759,
   GREATER_WARD_OFSHIELDING = 38760,
};

enum class BotTypeNumber : uint8
{
    ACTIVITY_TYPE_NUMBER = 1,
    GROUPER_TYPE_NUMBER = 2,
    GUILDER_TYPE_NUMBER = 3,
    CHATFILTER_NUMBER = 4 ,
    DUMMY_ATTACK_NUMBER = 5, 
    RPG_PHASE_NUMBER = 6,
    RPG_STYLE_NUMBER = 7,
    WORLD_PVP_LOCATION = 8
};

enum class GrouperType : uint8
{
    SOLO = 0,
    MEMBER = 1,
    LEADER_2 = 2,
    LEADER_3 = 3,
    LEADER_4 = 4,
    LEADER_5 = 5,
#ifndef MANGOSBOT_ZERO
    RAIDER_10 = 10,
    RAIDER_MAX = 25
#else
    RAIDER_20 = 20,
    RAIDER_MAX = 40
#endif
};

enum class GuilderType : uint8
{
    SOLO = 0,
    TINY = 30,
    SMALL = 50,
    MEDIUM = 70,
    LARGE = 120,
    MASSIVE = 250
};

enum class ActivePiorityType : uint8
{
    IS_REAL_PLAYER = 0,
    HAS_REAL_PLAYER_MASTER = 1,
    IN_GROUP_WITH_REAL_PLAYER,
    IS_RUNNING_TEST,
    IN_BATTLEGROUND,
    IN_INSTANCE,
    VISIBLE_FOR_PLAYER,
    IS_ALWAYS_ACTIVE,
    IN_COMBAT,
    IN_BG_QUEUE,
    IN_LFG,
    NEARBY_PLAYER,
    PLAYER_FRIEND,
    PLAYER_GUILD,
    NO_PATH,
    IN_ACTIVE_AREA,
    IN_ACTIVE_MAP,
    IN_INACTIVE_MAP,
    IN_EMPTY_SERVER,
    MAX_TYPE
};

enum ActivityType
{
    GRIND_ACTIVITY = 1,
    RPG_ACTIVITY = 2,
    TRAVEL_ACTIVITY = 3,
    OUT_OF_PARTY_ACTIVITY = 4,
    PACKET_ACTIVITY = 5,
    DETAILED_MOVE_ACTIVITY = 6,
    PARTY_ACTIVITY = 7,
    REACT_ACTIVITY = 8,
    ALL_ACTIVITY = 9,
    MAX_ACTIVITY_TYPE
};

class PacketHandlingHelper
{
public:
    void AddHandler(uint16 opcode, std::string handler, bool shouldDelay = false);
    void Handle(ExternalEventHelper &helper, ObjectGuid diagnosticActor = ObjectGuid());
    void AddPacket(const WorldPacket& packet, ObjectGuid diagnosticActor = ObjectGuid());
    std::unique_ptr<WorldPacket> TakeConsumableLootResponse();

private:
    std::map<uint16, std::string> handlers;
    std::map<uint16, bool> delay;
    // Penqle WorldPacket is move-only; stack of values fails copy-assign.
    // Use unique_ptr to keep the stack copyable-by-value-of-element.
    std::stack<std::unique_ptr<WorldPacket>> queue;
    std::unique_ptr<WorldPacket> consumableLootResponse;
    std::mutex m_botPacketMutex;
};

class ChatCommandHolder
{
public:
    ChatCommandHolder(std::string command, Player* owner = NULL,
                      uint32 type = CHAT_MSG_WHISPER, time_t time = 0)
        : command(command),
          ownerGuid(owner ? owner->GetObjectGuid() : ObjectGuid()),
          type(type), time(time) {}

    ChatCommandHolder(ChatCommandHolder const& other)
        : command(other.command), ownerGuid(other.ownerGuid),
          type(other.type), time(other.time) {}

    std::string GetCommand() const { return command; }
    ObjectGuid GetOwnerGuid() const { return ownerGuid; }
    uint32 GetType() const { return type; }
    time_t GetTime() const { return time; }

private:
    std::string command;
    ObjectGuid ownerGuid;
    uint32 type;
    time_t time;
};

class PlayerbotInteractionWake;

namespace ai { namespace botdiag { struct PartyStallView; } }

class PlayerbotAI : public PlayerbotAIBase
{
    friend class PlayerbotInteractionWake;
public:
	PlayerbotAI();
	PlayerbotAI(Player* bot);
	virtual ~PlayerbotAI();

    virtual void UpdateAI(uint32 elapsed, bool minimal = false);
    void CleanupExpiredValuesIfDue();
    void RequestValueCacheCleanup() { valueCacheCleanupRequested.store(true, std::memory_order_release); }

    void HandleCommands();
private:
    void PushChatCommand(ChatCommandHolder const& cmd);
    void UpdateAIInternal(uint32 elapsed, bool minimal = false) override;

    // Single-flight chat-reply pipeline (2026-09-19 fix, Hans's queue/async
    // root-cause investigation): non-blocking poll of pendingChatReplyFuture
    // below, called every tick from UpdateAI() itself -- BEFORE the
    // AllowActivity()/aiInternalUpdateDelay/CanUpdateAIInternal() gating
    // further down, so a reply that has already started never gets stuck
    // behind this bot being "asleep" for ordinary AI-action purposes. Does
    // nothing when !chatReplyInFlight. See the .cpp for the full contract
    // (ready/still-running/timed-out handling, exception safety, and why a
    // WorldSession* is deliberately never cached across the wait).
    void PollPendingChatReply();
public:
    static std::string BotStateToString(BotState state);
    std::string GetDefaultMovementStrategy();
    void EnsureDefaultMovementStrategy(Player* requester = nullptr);
	std::string HandleRemoteCommand(std::string command);
    void HandleCommand(uint32 type, const std::string& text, Player& fromPlayer, const uint32 lang = LANG_UNIVERSAL);
    void QueueChatResponse(uint32 msgType, ObjectGuid guid1, ObjectGuid guid2, std::string message, std::string chanName, std::string name, bool noDelay = false, bool playerDirected = false);
    void QueueChatContext(uint32 msgType, ObjectGuid guid1, std::string message, std::string chanName, std::string name);
    // True while a real-player reply is queued or a player-directed LLM
    // reply is in flight. Ambient bot-to-bot chatReplyInFlight is excluded.
    // Read from IsUpdateCritical/IsAIUpdateDue on the map owner thread.
    bool HasPlayerDirectedWake() const;
	void HandleBotOutgoingPacket(const WorldPacket& packet);
    void FinishConsumableLootResponse();
#ifdef MANGOSBOT_ZERO
    // WARLOCK_PET_AUTOCAST_FIX_20261120: owner-thread half of the
    // SMSG_PET_SPELLS event. HandleBotOutgoingPacket() only raises
    // warlockPetSpellsDirty (it may run off the owner thread); this applies
    // the warlock-pet autocast defaults to the bot's current pet.
    void ProcessWarlockPetAutocast();
    // Records an explicit autocast choice for a warlock pet spell chain, so
    // the defaults never override it. Owner thread of the bot.
    static void NoteExplicitWarlockPetAutocast(Player* owner, Pet* pet, uint32 spellId, bool enabled);
#endif
    uint32 GetTransitionGeneration() const { return transitionGeneration.load(std::memory_order_acquire); }
    bool IsTransitionContextCurrent(uint32 generation, uint32 mapId, uint32 instanceId) const;
    bool HasPendingTransition() const { return requestedTransition.load(std::memory_order_acquire) || transitionInProgress.load(std::memory_order_acquire); }
    static void RecordDiscardedTransitionWork();
    static uint64 ConsumeDiscardedTransitionWork();
    static uint64 ConsumeTransitionRequests();
    void RequestUrgentTransition(uint32 triggerId);
    void PrepareForUrgentTransition();
    bool ProcessPendingTransition();
    void ClearPendingTransition(uint32 expectedTriggerId = 0, bool stopMovement = false);
    void HandleMasterIncomingPacket(const WorldPacket& packet);
    void HandleMasterOutgoingPacket(const WorldPacket& packet);
	void HandleTeleportAck();
    void ChangeEngine(BotState type);
    void DoNextAction(bool minimal = false);
    bool CanDoSpecificAction(const std::string& name, bool isUseful = true, bool isPossible = true);
    virtual bool DoSpecificAction(const std::string& name, Event event = Event(), bool silent = false);
    void ChangeStrategy(const std::string& name, BotState type);
    void PrintStrategies(Player* requester, BotState type);
    void ClearStrategies(BotState type);
    std::list<std::string_view> GetStrategies(BotState type);
    bool ContainsStrategy(StrategyType type);
    bool HasStrategy(const std::string& name, BotState type);
    template<class T>
    T* GetStrategy(const std::string& name, BotState type);
    BotState GetState() { return currentState; };
    // EXPLORATION_AT_GENERIC_20261106: per-bot areatrigger credit throttle.
    ai::exploration_at::CreditState& GetExplorationAtState() { return explorationAtState; }

    ai::travel_fallback::ProgressState& GetPartialWalkProgress() { return partialWalkProgress; }
    // UNREACHABLE_DEST_MEMORY_20261127 (TravelGraphFallback.h)
    ai::travel_fallback::UnreachableMemory& GetUnreachableMemory() { return unreachableMemory; }
    // GROUP_TRAVEL_SHARE_20261127 (GroupTravelShare.h)
    ai::group_travel_share::PublishState& GetGroupTravelShareState() { return groupTravelShareState; }

    time_t GetFakeCombatIgnoreUntil() const { return fakeCombatIgnoreUntil; }
    void NoteFakeCombatIgnoreUntil(time_t until)
    {
        if (until > fakeCombatIgnoreUntil)
            fakeCombatIgnoreUntil = until;
    }
    // Filled only on this bot's AI thread while party-stall trace is on.
    void CopyPartyStallView(ai::botdiag::PartyStallView& out);
    void ResetStrategies(bool autoLoad = true);
    void ReInitCurrentEngine();
    void Reset(bool full = false);
    static bool IsTank(Player* player, bool inGroup = true);
    static bool IsHeal(Player* player, bool inGroup = true);
    // The caller must own the candidate's map, as for the live strategy reads above.
    static StrategyType GetPartyMemberRole(Player* player, bool ignoreTanks);
    bool IsRanged(Player* player, bool inGroup = true);
    bool IsMelee(Player* player, bool inGroup = true);
    Creature* GetCreature(ObjectGuid guid) const;
    Creature* GetAnyTypeCreature(ObjectGuid guid) const;
    Unit* GetUnit(ObjectGuid guid);
    static Unit* GetUnit(CreatureDataPair const* creatureDataPair);
    GameObject* GetGameObject(ObjectGuid guid);
    static GameObject* GetGameObject(GameObjectDataPair const* gameObjectDataPair);
    WorldObject* GetWorldObject(ObjectGuid guid);
    std::vector<Player*> GetPlayersInGroup();
    void DropQuest(uint32 questId);
    std::vector<const Quest*> GetAllCurrentQuests();
    std::vector<const Quest*> GetCurrentIncompleteQuests();
    std::set<uint32> GetAllCurrentQuestIds();
    std::set<uint32> GetCurrentIncompleteQuestIds();
    const Quest* GetCurrentIncompleteQuestWithId(uint32 questId);
    bool HasCurrentIncompleteQuestWithId(uint32 questId);
    std::vector<std::pair<const Quest*, uint32>> GetCurrentQuestsRequiringItemId(uint32 itemId);
    const AreaTableEntry* GetCurrentArea();
    const AreaTableEntry* GetCurrentZone();
    std::string GetLocalizedAreaName(const AreaTableEntry* entry);
    bool IsInCapitalCity();
    ChatChannelSource GetChatChannelSource(Player* bot, uint32 type, std::string channelName);
    bool SayToGuild(std::string msg, bool likePlayer = false);
    bool SayToWorld(std::string msg);
    bool SayToGeneral(std::string msg);
    bool SayToTrade(std::string msg);
    bool SayToLFG(std::string msg);
    bool SayToLocalDefense(std::string msg);
    bool SayToWorldDefense(std::string msg);
    bool SayToGuildRecruitment(std::string msg);
    bool SayToParty(std::string msg, bool likePlayer = false);
    bool SayToRaid(std::string msg);
    // NO_BOT_YELL_20261018: origin decides drop / say / yell, see BotYell.h.
    bool Yell(std::string msg, bool likePlayer = false,
              ai::bot_yell::Origin origin = ai::bot_yell::Origin::AUTONOMOUS);
    bool Say(std::string msg, bool likePlayer = false);
    bool Whisper(std::string msg, std::string receiverName, bool likePlayer = false);
    bool TellPlayer(Player* player, std::ostringstream &stream, PlayerbotSecurityLevel securityLevel = PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, bool isPrivate = true, bool ignoreSilent = false) { return TellPlayer(player, stream.str(), securityLevel, isPrivate, ignoreSilent); }
    bool TellPlayer(Player* player, std::string text, PlayerbotSecurityLevel securityLevel = PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, bool isPrivate = true, bool ignoreSilent = false);
    bool TellPlayerNoFacing(Player* player, std::ostringstream& stream, PlayerbotSecurityLevel securityLevel = PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, bool isPrivate = true, bool noRepeat = true, bool ignoreSilent = false) { return TellPlayerNoFacing(player, stream.str(), securityLevel, isPrivate, noRepeat, ignoreSilent); }
    bool TellPlayerNoFacing(Player* player, std::string text, PlayerbotSecurityLevel securityLevel = PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, bool isPrivate = true, bool noRepeat = true, bool ignoreSilent = false);
    bool TellDebug(Player* player, std::string text, std::string strategy = "debug", BotState state = BotState::BOT_STATE_NON_COMBAT){ if (HasStrategy(strategy, state)) return TellPlayerNoFacing(player, text, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, true, false); return false;}
    bool TellError(Player* player, std::string text, PlayerbotSecurityLevel securityLevel = PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, bool ignoreSilent = false);
    void SpellInterrupted(uint32 spellid);
    int32 CalculateGlobalCooldown(uint32 spellid);
    void InterruptSpell(bool withMeleeAndAuto = true);
    bool RemoveAura(const std::string& name);
    void RemoveShapeshift();
    void WaitForSpellCast(Spell *spell);
    bool PlaySound(uint32 emote);
    bool PlayEmote(uint32 emote);
    bool PlayAttackEmote(float chanceDivider);
    void Ping(float x, float y);
    void Poi(float x, float y, std::string icon_name = "This way", Player* player = nullptr, uint32 flags = 99, uint32 icon = 6 /* red flag */, uint32 icon_data = 0);
    Item * FindPoison() const;
    Item * FindConsumable(uint32 displayId) const;
    Item * FindBandage() const;
    Item* FindStoneFor(Item* weapon) const;
    Item* FindOilFor(Item* weapon) const;
#ifdef MANGOSBOT_ZERO
    void ImbueItem(Item* item, uint16 targetFlag, ObjectGuid targetGUID);
#else
    void ImbueItem(Item* item, uint32 targetFlag, ObjectGuid targetGUID);
#endif
    void ImbueItem(Item* item, uint8 targetInventorySlot);
    void ImbueItem(Item* item, Unit* target);
    void ImbueItem(Item* item);
    void EnchantItemT(uint32 spellid, uint8 slot, Item* item = nullptr);
    uint32 GetBuffedCount(Player* player, std::string spellname);

    bool GetSpellRange(std::string name, float* maxRange, float* minRange = nullptr);
    uint32 GetSpellCastDuration(Spell* spell);

    virtual bool HasAura(std::string spellName, Unit* player, bool maxStack = false, bool checkIsOwner = false, int maxAmount = -1, bool hasMyAura = false, int minDuration = 0, int auraTypeId = TOTAL_AURAS);
    virtual bool HasAnyAuraOf(Unit* player, ...);
    virtual bool HasMyAura(std::string spellName, Unit* player) { return HasAura(spellName, player, false, false, -1, true); }
    uint8 GetHealthPercent(const Unit& target) const;
    uint8 GetHealthPercent() const;
    uint8 GetManaPercent(const Unit& target) const;
    uint8 GetManaPercent() const;

    virtual bool IsInterruptableSpellCasting(Unit* player, std::string spell, uint8 effectMask);
    virtual bool HasAuraToDispel(Unit* player, uint32 dispelType);
    bool canDispel(const SpellEntry* entry, uint32 dispelType);
    static bool IsHealSpell(const SpellEntry* entry);

    static bool IsMiningNode(const GameObject* go);
    static bool IsHerb(const GameObject* go);

    bool HasSpell(std::string name) const;
    bool HasSpell(uint32 spellid) const;
    // Retain the diagnostic accessor/field for existing telemetry consumers.
    size_t GetSpellCapabilityCacheSize() const { return 0; }
    bool HasAura(uint32 spellId, Unit* player, bool checkOwner = false);
    Aura* GetAura(uint32 spellId, Unit* player, bool checkOwner = false);
    Aura* GetAura(std::string spellName, Unit* player, bool checkOwner = false);
    std::vector<Aura*> GetAuras(Unit* player, bool allAuras = true, bool positive = false);

    bool HasSpellItems(uint32 spellId, const Item* castItem) const;
    void DurabilityLoss(Item* item, double percent);

    SpellCastResult CheckSpellTargetAlignment(SpellEntry const* spellInfo, Unit* target);

    virtual bool CanCastSpell(std::string name, Unit* target, uint8 effectMask, Item* itemTarget = nullptr, bool ignoreRange = false, bool ignoreInCombat = false, bool ignoreMount = false, SpellCastResult* checkResult = nullptr);
    bool CanCastSpell(uint32 spellid, Unit* target, uint8 effectMask, bool checkHasSpell = true, Item* itemTarget = nullptr, bool ignoreRange = false, bool ignoreInCombat = false, bool ignoreMount = false, SpellCastResult* checkResult = nullptr);
    // QUEST_LOCK_KEY_USE_20261107: castItem (optional) is the item the spell is
    // cast from, e.g. the key of a LOCK_KEY_ITEM lock; nullptr = old lookup.
    bool CanCastSpell(uint32 spellid, GameObject* goTarget, uint8 effectMask, bool checkHasSpell = true, bool ignoreRange = false, bool ignoreInCombat = false, bool ignoreMount = false, SpellCastResult* checkResult = nullptr, Item* castItem = nullptr);
    bool CanCastSpell(uint32 spellid, float x, float y, float z, uint8 effectMask, bool checkHasSpell = true, Item* itemTarget = nullptr, bool ignoreRange = false, bool ignoreInCombat = false, bool ignoreMount = false, SpellCastResult* checkResult = nullptr);
    bool CanCastVehicleSpell(uint32 spellid, Unit* target);

    virtual bool CastSpell(std::string name, Unit* target, Item* itemTarget = nullptr, bool waitForSpell = true, uint32* outSpellDuration = nullptr);
    bool CastSpell(uint32 spellId, Unit* target, Item* itemTarget = nullptr, bool waitForSpell = true, uint32* outSpellDuration = nullptr);
    bool CastSpell(uint32 spellId, GameObject* goTarget, Item* itemTarget = nullptr, bool waitForSpell = true, uint32* outSpellDuration = nullptr);
    bool CastSpell(uint32 spellId, float x, float y, float z, Item* itemTarget = nullptr, bool waitForSpell = true, uint32* outSpellDuration = nullptr);
    bool CastPetSpell(uint32 spellId, Unit* target);
    bool CastVehicleSpell(uint32 spellId, Unit* target, float projectileSpeed, bool needTurn);
    bool CastVehicleSpell(uint32 spellId, float x, float y, float z);

    bool IsInVehicle(bool canControl = false, bool canCast = false, bool canAttack = false, bool canTurn = false, bool fixed = false, std::string vehicleName = "");

    uint32 GetEquipGearScore(Player* player, bool withBags, bool withBank);
    // mod-playerbots short forms.
    uint32 GetEquipGearScore(Player* player) { return GetEquipGearScore(player, false, false); }
    std::vector<Player*> GetRealPlayersInGroup();
    // mod-playerbots short forms: the error goes to the master, the cast
    // check uses effect mask 0 (any effect).
    bool TellError(std::string text) { return TellError(GetMaster(), text); }
    bool CanCastSpell(std::string name, Unit* target) { return CanCastSpell(name, target, 0); }
    uint32 GetEquipStatsValue(Player* player);
    bool HasSkill(SkillType skill);
    bool IsAllowedCommand(std::string text);
    float GetRange(std::string type);

    static ReputationRank GetFactionReaction(FactionTemplateEntry const* thisTemplate, FactionTemplateEntry const* otherTemplate);
    // cmangos uses sFactionTemplateStore.LookupEntry(N); Penqle uses sObjectMgr.GetFactionTemplateEntry(N).
    static bool friendToAlliance(FactionTemplateEntry const* templateEntry) { return GetFactionReaction(templateEntry, sObjectMgr.GetFactionTemplateEntry(1)) >= REP_NEUTRAL; }
    static bool friendToHorde(FactionTemplateEntry const* templateEntry) { return GetFactionReaction(templateEntry, sObjectMgr.GetFactionTemplateEntry(2)) >= REP_NEUTRAL; }
    bool IsFriendlyTo(FactionTemplateEntry const* templateEntry) { return GetFactionReaction(bot->GetFactionTemplateEntry(), templateEntry) >= REP_NEUTRAL; }
    bool IsFriendlyTo(uint32 faction) { return GetFactionReaction(bot->GetFactionTemplateEntry(), sObjectMgr.GetFactionTemplateEntry(faction)) >= REP_NEUTRAL; }
    static bool AddAura(Unit* unit, uint32 spellId);
    ReputationRank getReaction(FactionTemplateEntry const* factionTemplate) { return GetFactionReaction(bot->GetFactionTemplateEntry(), factionTemplate);}

    void InventoryIterateItems(IterateItemsVisitor* visitor, IterateItemsMask mask);
    void InventoryTellItems(Player* player, std::map<uint32, int> items, std::map<uint32, bool> soulbound);
    void InventoryTellItem(Player* player, ItemPrototype const* proto, int count, bool soulbound);
    std::list<Item*> InventoryParseItems(std::string text, IterateItemsMask mask);
    uint32 InventoryGetItemCount(FindItemVisitor* visitor, IterateItemsMask mask);
    std::string InventoryParseOutfitName(std::string outfit);
    ItemIds InventoryParseOutfitItems(std::string outfit);
    ItemIds InventoryFindOutfitItems(std::string name);

    void AccelerateRespawn(Creature* creature, float accelMod = 0);
    void AccelerateRespawn(ObjectGuid guid, float accelMod = 0) { Creature* creature = GetCreature(guid); if (creature) AccelerateRespawn(creature,accelMod); }

    std::list<Unit*> GetAllHostileUnitsAroundWO(WorldObject* wo, float distanceAround);
    std::list<Unit*> GetAllHostileNPCNonPetUnitsAroundWO(WorldObject* wo, float distanceAround);

    static void SendDelayedPacket(WorldSession* session, std::future<std::vector<std::pair<WorldPacket, uint32>>> futurePacket);
    void ReceiveDelayedPacket(std::future<std::vector<std::pair<WorldPacket, uint32>>> futurePacket);
 public:
    std::vector<Bag*> GetEquippedAnyBags();
    std::vector<Bag*> GetEquippedQuivers();
    std::vector<Item*> GetInventoryAndEquippedItems();
    std::vector<Item*> GetInventoryItems();
    uint32 GetInventoryItemsCountWithId(uint32 itemId);
    bool HasItemInInventory(uint32 itemId);
    bool HasNotFullStacksInBagsForLootItems(LootItemList &questLootItemList);
    bool HasQuestItemsInLootList(LootItemList &questLootItemList);
    bool HasQuestItemsInWOLootList(WorldObject* wo);
    bool CanLootSomethingFromWO(WorldObject* wo);
    PlayerbotHolder* GetHolder() const;
private:
    void InventoryIterateItemsInBags(IterateItemsVisitor* visitor);
    void InventoryIterateItemsInEquip(IterateItemsVisitor* visitor);   
    void InventoryIterateItemsInBank(IterateItemsVisitor* visitor);
    void InventoryIterateItemsInBuyBack(IterateItemsVisitor* visitor);

private:
    void _fillGearScoreData(Player *player, Item* item, std::vector<uint32>* gearScore, uint32& twoHandScore);
    bool IsTellAllowed(Player* player, PlayerbotSecurityLevel securityLevel = PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL);

public:
	Player* GetBot() { return bot; }
    Player* GetMaster() { return master; }

    // accessor for the active engine so
    // cpp can build heartbeat / debug payloads without being
    // a friend class. Read-only.
    Engine* GetCurrentEngine() { return currentEngine; }
    // LIVE_EXPORT_SCHED_20261018: real engine steps of this PlayerbotAI object
    // (counted in DoNextAction) and the WorldTimer::getMSTime() of the last one.
    // Written on the bot's AI owner thread (map worker or IdleBotAI pool), read
    // by LiveExporter on the world thread after MapManager::Update has joined.
    uint64 GetAIExecCount() const { return aiExecCount.load(std::memory_order_relaxed); }
    uint32 GetLastAIExecMs() const { return lastAIExecMs.load(std::memory_order_relaxed); }
    // Cached AllowActivity() verdict and its check time; never recomputes it.
    bool GetCachedAllowActivity(ActivityType type, time_t& checkedAt) const { checkedAt = allowActiveCheckTimer[type]; return allowActive[type]; }
    // Read-only per-state access for module diagnostics (mod-dungeon-clear's
    // strategy gate dumps what an engine actually carries when HasStrategy
    // disagrees with observed behavior).
    Engine* GetEngine(BotState type) { return engines[(uint8)type]; }

    // Heartbeat-cadence accumulator used by ::TickHeartbeat.
    // Public so the helper can advance it in-place every UpdateAI tick;
    // there's no behavior risk since it's a pure accumulator (no class
    // invariant tied to its value beyond "nonnegative").
    uint32 scboteHeartbeatAcc = 0;

    // One-shot "needs level/gear sync" flag. Set by OnBotSummoned
    // when the bot logs in; cleared by TickHeartbeat after the sync runs.
    // Reason for the deferral: at OnBotLogin time the bot's master link is
    // not yet established (cmangos sets it later in the .bot create flow),
    // so the sync code can't tell what level to match. We watch from the
    // tick path and run once master becomes available.
    bool scboteLevelSyncPending = false;

    // One-shot "teleport bot to master on first available tick" flag. Set
    // by OnBotSummoned; cleared by TickHeartbeat after the teleport runs.
    // Same deferral rationale as scboteLevelSyncPending: master link is
    // typically not set at OnBotLogin time. Without this, bots summoned
    // via `.bot add` come online at their last logout position — often a
    // different continent than the master, so they can't be invited to
    // group or interacted with normally. .
    bool scboteTeleportPending = false;

    // Last raid-encounter creature ID we applied strategies for. Used by
    // TickEncounter to detect target-change transitions
    // and add/remove the per-boss strategy bundles. 0 means "no encounter
    // strategies applied". A non-zero value that doesn't match the current
    // target's creature_id triggers a strategy reset for the new target.
    uint32 scboteLastEncounterCreatureId = 0;

    // BotActionLog: track last combat state so we only log STATE snapshots
    // on actual combat-state transitions (combat-enter / combat-exit).
    // Without this we'd spam the log with "still in combat" lines every
    // tick. -1 means "uninitialized" so the first observation always logs.
    int scboteLastCombatLogged = -1;

    //Checks if the bot is really a player. Players always have themselves as master.
    //
    // Sentinel comparison: bot sessions are tagged as either "disconnected/bot"
    // (the historical cmangos sentinel — what we pass to the WorldSession ctor)
    // or "<BOT>" (what `WorldSession::WorldSession` actually overwrites the
    // address to when sock==null at line 101 of WorldSession.cpp, regardless
    // of what remote_ip we pass). We must check BOTH because the ctor's
    // null-socket branch ignores the remote_ip parameter. Without the second
    // check, every bot was misclassified as a real player → HandleTeleportAck
    // early-return → cross-map far-teleport never completes → bot stuck mid-
    // teleport forever (every a bot / cross-continent bot). See     // 2026-05-07 root-cause investigation.
    bool IsRealPlayer()
    {
        std::string const& addr = bot->GetSession()->GetRemoteAddress();
        return addr != "disconnected/bot" && addr != "<BOT>";
    }
    bool IsRealPlayer(Unit* unit)
    {
        if (!unit->IsPlayer()) return false;
        std::string const& addr = ((Player*)unit)->GetSession()->GetRemoteAddress();
        return addr != "disconnected/bot" && addr != "<BOT>";
    }
    // Reads only the cached snapshot (see llmChatStrategyCache) -- never
    // HasStrategy() directly. HandleBotOutgoingPacket runs this cross-bot,
    // from whatever thread is broadcasting a GUILD/PARTY message (typically
    // a DB-query worker thread, not the target bot's own tick thread), so
    // touching Engine::strategies (an unguarded std::map) here would be a
    // data race against that bot's own ResetStrategies()/ChangeStrategy().
    bool IsLlmChatCapable()
    {
        if (sPlayerbotAIConfig.llmEnabled == 3)
            return true;
        if (sPlayerbotAIConfig.llmEnabled <= 0)
            return false;
        return llmChatStrategyCache.load(std::memory_order_relaxed);
    }
    bool IsSelfMaster() { return master ? (master == bot) : false; }
    //Bot has a master that is a player.
    bool HasRealPlayerMaster();
    //Bot has a master that is actively playing.
    bool HasActivePlayerMaster() const;
    //Checks if the bot is summoned as alt of a player
    bool IsAlt() { return HasRealPlayerMaster() && !sRandomPlayerbotMgr.IsRandomBot(bot); }
    //Get the group leader or the master of the bot.
    Player* GetGroupMaster() { return bot->InBattleGround() ? master : bot->GetGroup() ? (sObjectMgr.GetPlayer(bot->GetGroup()->GetLeaderGuid()) ? sObjectMgr.GetPlayer(bot->GetGroup()->GetLeaderGuid()) : master) : master; }

    bool IsGroupLeader() { return bot->GetGroup() && bot->GetGroup()->GetLeaderGuid() == bot->GetObjectGuid(); }

    //Check if player is safe to use.    
    static bool IsSafe(Player* player, WorldObject* obj) {return obj && obj->GetMapId() == player->GetMapId() && obj->GetInstanceId() == player->GetInstanceId() && (!obj->IsPlayer() || !((Player*)obj)->IsBeingTeleported() || !((Player*)obj)->GetSession()->GetPlayer()); }
    bool IsSafe(WorldObject* obj) { return IsSafe(bot, obj); }
    bool IsSafe(Player* player) { return IsSafe(bot, player); }

    //Returns a semi-random (cycling) number that is fixed for each bot.
    uint32 GetFixedBotNumber(BotTypeNumber typeNumber, uint32 maxNum = 100, float cyclePerMin = 1, bool ignoreGuid = false); 

    GrouperType GetGrouperType();
    GuilderType GetGuilderType();
    uint32 GetMaxPreferedGuildSize();

    bool HasPlayerNearby(WorldPosition pos, float range);
    bool HasPlayerNearby(float range = sPlayerbotAIConfig.reactDistance);
    bool HasManyPlayersNearby(uint32 trigerrValue = 20, float range = sPlayerbotAIConfig.sightDistance);
    bool ChannelHasRealPlayer(std::string channelName);


    ActivePiorityType GetPriorityType();
    std::pair<uint32,uint32> GetPriorityBracket(ActivePiorityType type);
    bool AllowActive(ActivityType activityType);
    bool AllowActivity(ActivityType activityType = ALL_ACTIVITY, bool checkNow = false);

    bool HasCheat(BotCheatMask mask) const;
    BotCheatMask GetCheat() { return cheatMask; }
    void SetCheat(BotCheatMask mask) { cheatMask = mask; }

    // Cache master's GUID alongside the raw pointer so we can revalidate
    // the pointer each tick against ObjectAccessor — if the master Player
    // was destroyed (logout / disconnect) since SetMaster() was called,
    // FindPlayer(masterGuid) returns nullptr (or a different live Player)
    // and we null `master` BEFORE any deref. See RevalidateMasterPointer.
    // 2026-05-05: bot crashed with
    // EXECUTE at 0x0 in UpdateAI's logout-cancel block right after the
    // master (the master) disconnected — `if (master && IsInCombat(master))`
    // dereferenced a freed Player. The `master &&` guard catches null
    // but not dangling.
    void SetMaster(Player* m)
    {
        this->master = m;
        this->masterGuid = m ? m->GetObjectGuid() : ObjectGuid();
        this->masterGuidShadow.store(this->masterGuid.GetRawValue(), std::memory_order_relaxed);
    }

    // Null `master` if the Player it points at is gone. Was an inline block at
    // the top of UpdateAI; it is a method now because the TICK is not the only
    // path that dereferences the pointer - the LOGOUT path does too, and that is
    // exactly where a master who just disconnected leaves a dangling pointer
    // behind (see PlayerbotHolder::LogoutPlayerBot).
    void RevalidateMasterPointer();
    AiObjectContext* GetAiObjectContext() { return aiObjectContext; }
    // LLM behavior director state (AiPlayerbot.LlmBehavior.*). Only touched
    // on this bot's own update; see LlmBehaviorDirector.h.
    LlmBehaviorBotState& GetLlmBehaviorState() { return llmBehaviorState; }
    void SetAiObjectContext(AiObjectContext* aiObjectContext) { this->aiObjectContext = aiObjectContext; }
    ChatHelper* GetChatHelper() { return &chatHelper; }
    bool IsOpposing(Player* player);
    static bool IsOpposing(uint8 race1, uint8 race2);
    PlayerbotSecurity* GetSecurity() { return &security; }

    WorldPosition GetJumpDestination() { return jumpDestination; }
    void SetJumpDestination(const WorldPosition& pos) { jumpDestination = pos; }
    void ResetJumpDestination() { jumpDestination = WorldPosition(); }

    bool IsJumping() { return jumpTime; }
    void SetFallAfterJump() { fallAfterJump = true; }
    void SetJumpTime(uint32 time) { jumpTime = time; }
    // JUMP_LANDING_FIX_20261101: arm the stuck-jump safety net for a jump the
    // bot started itself (JumpAction::DoJump). Knockbacks do not arm it.
    void MarkBotJump() { jumpFixArmed = true; jumpFixLandedMs = 0; jumpFixStuckSinceMs = 0; jumpFixSeenJumpTime = 0; jumpFixSeenAtMs = 0; jumpFixSeenRemainMs = 0; }
    // JUMP_LANDING_FIX_20261101: end a jump: optionally place the bot at (x, y, z)
    // with the same stop/land packets as the normal landing, clear m_fallStartZ
    // and the jump state.
    void ForceJumpLanding(bool relocate, float x, float y, float z);
    // JUMP_LANDING_FIX_20261101: land a pending jump (jumpTime != 0) at its stored
    // landing point (or the ground under the bot) via ForceJumpLanding; returns the z used.
    float LandPendingJump();
    // JUMP_LANDING_FIX_20261101: recover an own jump whose landing was missed.
    void RecoverStuckJump(uint32 curTime);
    bool CanMove();
    void StopMoving();
    bool IsInRealGuild();
    void SetPlayerFriend(bool isFriend) {isPlayerFriend = isFriend;}
    bool IsPlayerFriend() { return isPlayerFriend; }
    bool HasPlayerRelation();

    bool IsStateActive(BotState state) const;
    time_t GetCombatStartTime() const;

    void OnCombatStarted();
    void OnCombatEnded();
    void OnDeath();
    void OnResurrected();
    
    void SetActionDuration(const Action* action);
    void SetActionDuration(uint32 duration);

    // Event-driven loot registration: Unit::DealDamage() (core) calls this the
    // instant a creature becomes lootable, so this bot's own serialized
    // UpdateAI() pass can register the corpse into "available loot"
    // immediately instead of waiting for the probabilistic "often" trigger
    // (AddAllLootAction). Just an atomic store -- safe to call from any
    // thread. Consumed via pendingLootableGuid.exchange(0, ...) at the top of
    // UpdateAI(); "add all loot" is left completely unchanged as a fallback.
    void NotifyLootable(uint64 guidRaw) { pendingLootableGuid.store(guidRaw, std::memory_order_release); }

    // ComeToSpeaker group handoff -- same atomic store/exchange shape as
    // NotifyLootable()/pendingLootableGuid. Request is produced on the bot
    // map tick and consumed on the world thread (UpdateSessions). Result is
    // produced on the world thread and consumed at the top of UpdateAI.
    // GUIDs and a result code only; never a Player* or Group*.
    bool RequestComeToSpeakerGroup(uint64 requesterGuid);
    uint64 PeekComeToSpeakerGroupRequest() const { return pendingComeToSpeakerGroupRequester.load(std::memory_order_acquire); }
    uint64 TakeComeToSpeakerGroupRequest() { return pendingComeToSpeakerGroupRequester.exchange(0, std::memory_order_acq_rel); }
    uint32 PeekComeToSpeakerGroupResultCode() const { return pendingComeToSpeakerGroupResultCode.load(std::memory_order_acquire); }
    uint32 GetComeToSpeakerGroupEpoch() const { return comeToSpeakerGroupEpoch.load(std::memory_order_acquire); }
    // Bump generation and drop any unconsumed group request/result so a
    // cancel cannot be overtaken by a late world-thread join.
    void InvalidateComeToSpeakerGroupHandoff(uint32& discardedResultCode, uint64& discardedRequesterGuid);
    void NotifyComeToSpeakerGroupResult(uint64 requesterGuid, uint32 resultCode, uint32 epoch);
    bool TakeComeToSpeakerGroupResult(uint64& requesterGuid, uint32& resultCode, uint32& epoch);

    // ComeToSpeaker auto-group leave -- same GUID+code atomics as the group
    // create handoff. Request is produced on cancel (map tick) and consumed
    // on the world thread. Result is consumed at the top of UpdateAI.
    bool RequestComeToSpeakerLeave(uint64 requesterGuid);
    uint64 PeekComeToSpeakerLeaveRequest() const { return pendingComeToSpeakerLeaveRequester.load(std::memory_order_acquire); }
    uint64 TakeComeToSpeakerLeaveRequest() { return pendingComeToSpeakerLeaveRequester.exchange(0, std::memory_order_acq_rel); }
    void NotifyComeToSpeakerLeaveResult(uint64 requesterGuid, uint32 resultCode);
    bool TakeComeToSpeakerLeaveResult(uint64& requesterGuid, uint32& resultCode);

    const Action* GetLastExecutedAction(BotState state) const;

    bool IsImmuneToSpell(uint32 spellId) const;

    bool IsInPve();
    bool IsInPvp();
    bool IsInRaid();

    // Ends the duel this bot is in (requested or started) the way a client
    // does: CMSG_DUEL_CANCELLED, so the core removes the flag and cleans up
    // both players. Returns true if a duel was ended. With minAgeSeconds, a
    // duel younger than that (or still counting down) is left alone. `reason`
    // only goes into the [DUEL_WATCHDOG] log line.
    bool CancelDuel(const char* reason, uint32 minAgeSeconds = 0);

    void SetMoveToTransport(bool flag = true) { isMovingToTransport = flag; }
    bool GetMoveToTransport() { return isMovingToTransport; }

    void SetShouldLogOut(bool val = true) { shouldLogOut = val; }
    bool GetShouldLogOut() { return shouldLogOut; }

    PlayerTalentSpec GetTalentSpec();

        // Role handed out by the dungeon finder (LFT_ROLE_* bits: 1 tank,
        // 2 heal, 4 damage; 0 = none). Overrides the talent-derived combat
        // strategy in AiFactory, and survives ResetStrategies() - which is the
        // whole point, since that runs whenever the master changes, i.e. right
        // when the bot joins the player's group.
        // Modules set this while a bot runs an activity that stands the
        // party on top of TELEPORT areatriggers (a dungeon-clear run parks
        // right at instance entrances/exits): the stock "area trigger" relay
        // must not port such a bot out mid-run - live, the run's tank walked
        // into the Deadmines exit trigger and vanished ("leader tank
        // vanished"; caught by a gdb trap on Player::TeleportTo under
        // AreaTriggerAction::Execute). See that action for the gate.
        void SetSuppressAreaTriggerRelay(bool on) { m_suppressAreaTriggerRelay = on; }
        bool IsAreaTriggerRelaySuppressed() const { return m_suppressAreaTriggerRelay; }

        void SetForcedRole(uint8 role) { m_forcedRole = role; }
        uint8 GetForcedRole() const { return m_forcedRole; }
    void UpdateTalentSpec(PlayerTalentSpec spec = PlayerTalentSpec::TALENT_SPEC_INVALID);

    bool CanEnterArea(const AreaTrigger* area);
    void Unmount();

    void QueuePacket(WorldPacket& pkt);

    // Single-flight chat-reply pipeline (2026-09-19 fix; encapsulation fix
    // 2026-09-19): the ONLY way ChatReplyAction::ChatReplyDo()
    // (PlayerbotChatAI.cpp -- not a member of PlayerbotAI, so it cannot
    // reach the protected chatReplyInFlight/pendingChatReplyFuture/
    // pendingChatReplyStarted fields below directly) hands off a freshly
    // dispatched std::async future. Stores the future, stamps
    // pendingChatReplyStarted = time(0), and sets chatReplyInFlight = true.
    // Call this only once immediately after a successful std::async
    // dispatch; PollPendingChatReply() is the sole reader/clearer of this
    // state afterwards. playerDirected is the dispatched ChatQueuedReply's
    // m_playerDirected: it drives playerDirectedChatReplyInFlight, not the
    // generic chatReplyInFlight single-flight gate.
    void StartPendingChatReply(std::future<std::vector<std::pair<WorldPacket, uint32>>> future, bool playerDirected = false);

    float GetLevelFloat() const;

    static bool CanSpellClick(Player* bot, uint32 entry);
    bool CanSpellClick(ObjectGuid guid) const;
    bool HandleSpellClick(uint32 entry);
    bool HandleSpellClick(ObjectGuid guid);

    void SetLastEvent(Event& event) { lastEvent = event; }
    Event& GetLastEvent() { return lastEvent; }

#ifdef BUILD_ELUNA
    MaNGOS::unique_weak_ptr<PlayerbotAI> GetWeakPtr() const { return m_weakRef; }
    void SetWeakPtr(MaNGOS::unique_weak_ptr<PlayerbotAI> weakRef) { m_weakRef = std::move(weakRef); }
#endif

private:
    bool UpdateAIReaction(uint32 elapsed, bool minimal, bool isStunned);
    void UpdateFaceTarget(uint32 elapsed, bool minimal);

protected:
	Player* bot;
	Player* master;
	uint8 m_forcedRole = 0;
	bool m_suppressAreaTriggerRelay = false;
	// GUID-shadow of `master` so we can verify the pointer is still
	// alive each tick without dereferencing it. Set in SetMaster().
	// Used by RevalidateMasterPointer() at the top of UpdateAI.
	ObjectGuid masterGuid;
	// Atomic shadow of masterGuid's raw value, for the one confirmed
	// cross-thread reader: HandleBotOutgoingPacket(), reached via
	// ServerScript::CanPacketSend() on World::ProcessAsyncPackets()'s
	// dedicated thread whenever a GUILD/PARTY/WHISPER/CHANNEL/OFFICER/RAID
	// chat packet is broadcast to this bot's session (WorldSession.cpp
	// GetChatPacketProcessingType() -> PACKET_PROCESS_DB_QUERY). masterGuid
	// itself stays a plain field for every other (main-thread-only) reader.
	std::atomic<uint64> masterGuidShadow{0};
#ifdef MANGOSBOT_ZERO
	// WARLOCK_PET_AUTOCAST_FIX_20261120: set by HandleBotOutgoingPacket() on
	// SMSG_PET_SPELLS (any thread), consumed by ProcessWarlockPetAutocast()
	// on the owner thread. Starts true so a pet that was already loaded
	// before this AI was attached is processed once.
	std::atomic<bool> warlockPetSpellsDirty{true};
#endif
	uint32 accountId;
    AiObjectContext* aiObjectContext;
    Engine* currentEngine;
    ReactionEngine* reactionEngine;
    Engine* engines[(uint8)BotState::BOT_STATE_ALL];
    BotState currentState;
    ChatHelper chatHelper;
    std::queue<ChatCommandHolder> chatCommands;
    std::mutex chatCommandsMutex;
    std::queue<ChatQueuedReply> chatReplies;
    std::mutex chatRepliesMutex;

    // Single-flight chat-reply pipeline (2026-09-19 fix): at most one LLM
    // generation in flight per bot at a time. Set true at exactly one place
    // (the std::async dispatch in ChatReplyAction::ChatReplyDo(), right
    // before ai->pendingChatReplyFuture is assigned) and cleared at exactly
    // one place (PollPendingChatReply(), on ready/exception/timeout, always
    // -- see the .cpp). The chatReplies queue is never touched again while
    // this is true, which is what keeps it strictly FIFO and prevents the
    // old catch-up-burst of several std::async calls firing back to back
    // after the bot was untouched for a while. No WorldSession* is stored
    // here -- PollPendingChatReply() re-fetches bot->GetSession() fresh at
    // completion time instead of caching it across the (possibly ~120s)
    // wait, per Hans's review (a cached raw session pointer could go stale
    // if the bot logs out/reconnects while a reply is still in flight).
    std::atomic<bool> chatReplyInFlight{false};
    // Set only after a real-player ChatQueuedReply is already in chatReplies.
    // Cleared at UpdateAI exit by store(false) then re-scan under the mutex.
    std::atomic<bool> playerDirectedReplyWake{false};
    // True only while the in-flight std::async reply was dispatched from a
    // player-directed ChatQueuedReply. Ambient bot-to-bot LLM uses
    // chatReplyInFlight without this flag, so it cannot make the bot critical.
    std::atomic<bool> playerDirectedChatReplyInFlight{false};
    std::future<std::vector<std::pair<WorldPacket, uint32>>> pendingChatReplyFuture;
    time_t pendingChatReplyStarted = 0;

    LlmBehaviorBotState llmBehaviorState;

    std::mutex updateExecutionMutex;
    // Map/instance transitions invalidate movement and AI work calculated in
    // the previous world context. These atomics are also read by Arch2 worker
    // queues without touching mutable AI state.
    std::atomic<uint32> transitionGeneration{1};
    std::atomic<bool> urgentTransitionPending{false};
    struct PendingTransitionState
    {
        uint32 triggerId = 0;
        uint32 sourceMapId = 0;
        uint32 sourceInstanceId = 0;
        uint32 startedAtMs = 0;
        uint32 lastAttemptAtMs = 0;
        uint32 attempts = 0;
    };
    std::mutex pendingTransitionMutex;
    PendingTransitionState pendingTransition;
    static std::atomic<uint64> discardedTransitionWork;
    static std::atomic<uint64> transitionRequests;
    std::atomic<bool> transitionInProgress{false};
    std::atomic<uint32> requestedTransition{0};
    // See NotifyLootable() above. 0 = empty; otherwise the raw ObjectGuid of
    // a corpse reported lootable by Unit::DealDamage() and not yet consumed.
    std::atomic<uint64> pendingLootableGuid{0};
    std::atomic<uint64> pendingComeToSpeakerGroupRequester{0};
    std::atomic<uint64> pendingComeToSpeakerGroupResultRequester{0};
    std::atomic<uint32> pendingComeToSpeakerGroupResultCode{0};
    std::atomic<uint32> pendingComeToSpeakerGroupResultEpoch{0};
    std::atomic<uint32> comeToSpeakerGroupEpoch{0};
    std::atomic<uint64> pendingComeToSpeakerLeaveRequester{0};
    std::atomic<uint64> pendingComeToSpeakerLeaveResultRequester{0};
    std::atomic<uint32> pendingComeToSpeakerLeaveResultCode{0};
    PacketHandlingHelper botOutgoingPacketHandlers;
    PacketHandlingHelper masterIncomingPacketHandlers;
    PacketHandlingHelper masterOutgoingPacketHandlers;
    CompositeChatFilter chatFilter;
    PlayerbotSecurity security;
    std::map<std::string, time_t> whispers;
    std::pair<ChatMsg, time_t> currentChat;
    static std::set<std::string> unsecuredCommands;
    bool allowActive[MAX_ACTIVITY_TYPE];
    time_t allowActiveCheckTimer[MAX_ACTIVITY_TYPE];
    bool inCombat = false;
    bool isMoving = false;
    std::atomic<uint64> aiExecCount{0};  // LIVE_EXPORT_SCHED_20261018, see GetAIExecCount()
    std::atomic<uint32> lastAIExecMs{0}; // LIVE_EXPORT_SCHED_20261018
    bool isWaiting = false;
    BotCheatMask cheatMask = BotCheatMask::none;
    WorldPosition jumpDestination;
    uint32 jumpTime;
    bool fallAfterJump;
    bool jumpFixArmed = false;        // JUMP_LANDING_FIX_20261101: own jump not yet settled on the ground
    uint32 jumpFixLandedMs = 0;       // JUMP_LANDING_FIX_20261101: when the landing block last landed it
    uint32 jumpFixStuckSinceMs = 0;   // JUMP_LANDING_FIX_20261101: start of the current stuck observation
    uint32 jumpFixSeenJumpTime = 0;   // JUMP_LANDING_FIX_20261101 timeout: jumpTime value being timed
    uint32 jumpFixSeenAtMs = 0;       // JUMP_LANDING_FIX_20261101 timeout: when that value was first seen
    uint32 jumpFixSeenRemainMs = 0;   // JUMP_LANDING_FIX_20261101 timeout: its remaining flight time then (capped)
    env_heartbeat::Reported envReported; // LAVA_RING_FIX_20261028: last rest position reported to the core
    uint32 faceTargetUpdateDelay;
    uint32 lastValueCacheCleanupMs = 0;
    uint32 startQuestDryZone = 0;
    ai::travel_fallback::ProgressState partialWalkProgress; // Map-owner movement dispatch.
    ai::travel_fallback::UnreachableMemory unreachableMemory; // UNREACHABLE_DEST_MEMORY_20261127: own update only
    ai::group_travel_share::PublishState groupTravelShareState; // GROUP_TRAVEL_SHARE_20261127: own update only
    time_t fakeCombatIgnoreUntil = 0; // Upper bound on the map-owned fake-combat slots.
    ai::exploration_at::CreditState explorationAtState; // EXPLORATION_AT_GENERIC_20261106
    std::atomic<bool> valueCacheCleanupRequested{false};
    // Cached HasStrategy("ai chat", BOT_STATE_NON_COMBAT), refreshed only from
    // this bot's own safe context: the ctor, and the exact three engines[...]
    // mutation points that can touch BOT_STATE_NON_COMBAT -- ResetStrategies(),
    // ChangeStrategy() and ClearStrategies(). A repo-wide audit (981/981 files
    // under mod-playerbots/src/playerbot) confirmed these four sites are the
    // complete mutation surface for BOT_STATE_NON_COMBAT, so the former
    // per-tick safety-net refresh in UpdateAIInternal() was removed -- it is
    // no longer needed and only cost a HasStrategy() walk every tick for
    // every bot. Read from IsLlmChatCapable(), including cross-bot/cross-
    // thread (e.g. the generic GUILD top-N responder gate) -- never read
    // Engine::strategies directly from outside this bot's own thread. Plain
    // relaxed load/store throughout: this is a single independent flag with
    // no other memory it needs to be ordered against, so relaxed is
    // sufficient (see repo-wide audit writeup for the reasoning).
    std::atomic<bool> llmChatStrategyCache{false};
    // Throttle state for the PlayerbotChatRegistry guildId refresh (see
    // PlayerbotChatRegistry.h and the check in UpdateAIInternal()). Both are
    // touched only from this bot's own tick thread, plain (non-atomic)
    // members are fine. lastPublishedGuildId mirrors whatever guildId was
    // last handed to PlayerbotChatRegistry (at construction, or the last
    // throttled UpdateGuild() call) so the throttle only calls back into
    // the registry when the value actually changed, per Taak 2's
    // requirement -- not merely once every ~5s regardless.
    time_t lastGuildIdCheckTime = 0;
    uint32 lastPublishedGuildId = 0;
    // Duel watchdog (see DuelWatchdog.h and UpdateDuelWatchdog()): which duel
    // this bot was last seen in (raw guid of its flag) and since when. The
    // core keeps no request time. Only touched on this bot's own tick thread.
    std::uint64_t duelWatchId = 0;
    time_t duelWatchSince = 0;
    void UpdateDuelWatchdog();
    // NAV_UNSTUCK_20261015: navmesh-island rescue state (NavUnstuck.h). Only
    // touched on this bot's own tick thread.
    NavUnstuckState navUnstuckState;
    // START_ZONE_LOCK_20261018 (return): StartZoneLock.h, TravelMgr::UpdateStartZoneReturn.
    // Only touched on this bot's own tick thread; one login session.
    ai::start_zone_lock::ReturnState startZoneReturnState;
    bool isPlayerFriend = false;
    bool isMovingToTransport = false;
    bool shouldLogOut = false;
    // Only enabled synchronously while handling the exact console "debug ... stuck" request.
    // Separate from normal chat recording; never forwarded to a player.
    bool m_stuckDiagnosticCapture = false;
    std::vector<std::string> m_stuckDiagnosticLines;
    bool m_recordMessages = false;
    bool m_recordIncommingMessages = false;
    std::vector<std::string> m_recordedMessages;
    Event lastEvent;

public:
    NavUnstuckState& GetNavUnstuckState() { return navUnstuckState; } // NAV_UNSTUCK_20261015
    ai::start_zone_lock::ReturnState& GetStartZoneReturnState() { return startZoneReturnState; } // START_ZONE_LOCK_20261018
    // Direct read-only diagnostic dispatch: bypasses AI engine action bookkeeping.
    std::string CaptureStuckDiagnostic();
    void CaptureStuckDiagnosticLine(const std::string& text);
    void RecordMessages(bool record, bool incomming = false) { m_recordMessages = record; m_recordIncommingMessages = incomming; if (!record) m_recordedMessages.clear(); }
    bool IsRecordingMessages() const { return m_recordMessages; }
    bool IsRecordingIncommingMessages() const { return m_recordIncommingMessages; }
    std::vector<std::string> GetRecordedMessages() { m_recordMessages = false; m_recordIncommingMessages= false; auto msgs = m_recordedMessages; m_recordedMessages.clear(); return msgs; }
    void ClearRecordedMessages() { m_recordedMessages.clear(); m_recordMessages = false; m_recordIncommingMessages = false;}

#ifdef BUILD_ELUNA
    MaNGOS::unique_weak_ptr<PlayerbotAI> m_weakRef;
#endif
};

template<typename T>
T* PlayerbotAI::GetStrategy(const std::string& name, BotState type)
{
    return  dynamic_cast<T*>(engines[(uint8)type]->GetStrategy(name));
}
