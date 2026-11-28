#pragma once

// ENV_HAZARD_ENDPOINT_20261020: keep movement end points out of harmful
// trap game objects (campfires, braziers, ...) and out of the bot's own
// hazard memory ("hazards", HazardsValue.h). Default off:
// AiPlayerbot.EnvHazardAvoid.Enable = 0.
//
// Only END POINT SELECTION changes. Called once per end point computation
// by MoveToTravelTargetAction / MoveToRpgTargetAction / FindCorpseAction,
// never from a trigger, never per tick on its own, never wakes a bot.
//
// Thread safety
//  - TrapHazardCache::Get() is a C++11 function-local static ("magic
//    static"): the first caller builds it, concurrent first callers block
//    until it is built, and every later reader sees the finished object
//    (the standard guarantees the happens-before). After construction the
//    object is never written again, so concurrent reads from the IdleBotAI
//    pool threads (one task per map) and the map threads are data-race free.
//  - Its inputs (gameobject_template map, spell store, SpellRadius.dbc) are
//    loaded at startup before any bot logs in. The only runtime reload in
//    this core reloads spawns (".reload gameobject" -> LoadGameobjects), not
//    templates, so the cache cannot go stale.
//  - The grid search only reads the bot's own map. Bot AI for one map runs
//    as one task while the map thread waits for it (Map.cpp:2384-2388,
//    "never fan out bots"), the same model the existing NearestGameObjects /
//    CollisionValue grid searches rely on. dont_load = true: never loads a
//    grid; unloaded cells simply contribute nothing.
//  - EndpointCache is a plain member of a per-bot Action object (one
//    ActionContext per AiObjectContext per bot), touched only by that bot's
//    own update.

#include "EnvHazardGeometry.h"
#include "playerbot/playerbot.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/values/HazardsValue.h"
#include "Database/DBCStores.h"
#include "Maps/GridNotifiers.h"
#include "Maps/GridNotifiersImpl.h"
#include "Maps/CellImpl.h"
#include <algorithm>
#include <ctime>
#include <list>
#include <unordered_map>
#include <vector>

namespace ai
{
namespace env_hazard
{
    struct TrapHazardInfo
    {
        float activation;   // trap.radius as GameObject::Update uses it (0 -> 3 for cooldown==3)
        float spellRadius;  // largest damaging effect radius, 0 = single target
    };

    class TrapHazardCache
    {
    public:
        static TrapHazardCache const& Get()
        {
            static TrapHazardCache const instance; // thread-safe one-time init
            return instance;
        }

        TrapHazardInfo const* Find(uint32 entry) const
        {
            auto const it = m_entries.find(entry);
            return it == m_entries.end() ? nullptr : &it->second;
        }

        bool Empty() const { return m_entries.empty(); }
        // Largest reach of any cached trap without the bot's own size; capped
        // so one exotic trap can not blow up the search radius for everybody.
        float MaxReach() const { return m_maxReach; }
        size_t Size() const { return m_entries.size(); }

    private:
        static bool IsHarmfulEffect(SpellEntry const* s, int i)
        {
            switch (s->Effect[i])
            {
                case SPELL_EFFECT_SCHOOL_DAMAGE:
                case SPELL_EFFECT_ENVIRONMENTAL_DAMAGE:
                case SPELL_EFFECT_HEALTH_LEECH:
                    return true;
                case SPELL_EFFECT_APPLY_AURA:
                case SPELL_EFFECT_PERSISTENT_AREA_AURA:
                case SPELL_EFFECT_APPLY_AREA_AURA_PARTY:
                    return s->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_DAMAGE ||
                           s->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_LEECH ||
                           s->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_DAMAGE_PERCENT;
                default:
                    return false;
            }
        }

        TrapHazardCache() : m_maxReach(0.0f)
        {
            for (auto const& itr : sObjectMgr.GetGameObjectInfoMap())
            {
                GameObjectInfo const& info = itr.second;
                if (info.type != GAMEOBJECT_TYPE_TRAP || !info.trap.spellId)
                    continue;

                // Same activation rule as GameObject::Update (GameObject.cpp:534-548):
                // radius 0 only auto-fires for cooldown == 3 (then radius 3).
                float activation = float(info.trap.radius);
                if (activation <= 0.0f)
                {
                    if (info.trap.cooldown != 3)
                        continue;
                    activation = 3.0f;
                }

                SpellEntry const* spell = sServerFacade.LookupSpellInfo(info.trap.spellId);
                if (!spell)
                    continue;

                bool harmful = false;
                float spellRadius = 0.0f;
                for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
                {
                    if (!IsHarmfulEffect(spell, i))
                        continue;
                    harmful = true;
                    // Direct DBC read: GetSpellRadius() lives in namespace Spells
                    // (SpellEntry.h:37,100), SpellRadiusEntry::Radius (DBCStructure.h:590).
                    if (spell->EffectRadiusIndex[i])
                        if (SpellRadiusEntry const* re = sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[i]))
                            spellRadius = std::max(spellRadius, re->Radius);
                }
                if (!harmful)
                    continue;

                m_entries.emplace(info.id, TrapHazardInfo{ activation, spellRadius });
                m_maxReach = std::max(m_maxReach,
                    std::max(activation + DEFAULT_WORLD_OBJECT_SIZE, spellRadius));
            }
            m_maxReach = std::min(m_maxReach, kMaxSearchReach);
            sLog.outString("ENV_HAZARD_ENDPOINT: %u harmful trap templates cached, max reach %.1f yd",
                uint32(m_entries.size()), m_maxReach);
        }

        static constexpr float kMaxSearchReach = 25.0f;
        std::unordered_map<uint32, TrapHazardInfo> m_entries;
        float m_maxReach;
    };

    // Grid check: only spawned, unowned (no hunter traps) harmful traps.
    class HarmfulTrapCheck
    {
    public:
        HarmfulTrapCheck(TrapHazardCache const& cache, float x, float y, float range)
            : m_cache(cache), m_x(x), m_y(y), m_range(range) {}
        bool operator()(GameObject* go) const
        {
            if (!go || !go->isSpawned() || !go->GetOwnerGuid().IsEmpty())
                return false;
            if (!m_cache.Find(go->GetEntry()))
                return false;
            float const dx = go->GetPositionX() - m_x, dy = go->GetPositionY() - m_y;
            return dx * dx + dy * dy <= m_range * m_range;
        }
    private:
        TrapHazardCache const& m_cache;
        float m_x, m_y, m_range;
    };

    inline bool Enabled() { return sPlayerbotAIConfig.envHazardAvoidEnable; }
    inline float Margin() { return sPlayerbotAIConfig.envHazardAvoidMargin; }

    // One small grid search around (x, y): every harmful trap whose reach can
    // touch the circle of radius `around`, plus the bot's hazard memory.
    inline void Collect(Player* bot, std::list<HazardPosition> const& memory,
        float x, float y, float around, std::vector<Circle>& out)
    {
        out.clear();
        float const botSize = bot->GetObjectBoundingRadius();

        for (HazardPosition const& h : memory)
            if (h.first.getMapId() == bot->GetMapId())
                out.push_back({ h.first.getX(), h.first.getY(), h.first.getZ(), h.second });

        TrapHazardCache const& cache = TrapHazardCache::Get();
        Map* map = bot->GetMap();
        if (cache.Empty() || !map)
            return;

        float const range = around + cache.MaxReach() + botSize;
        std::list<GameObject*> gos;
        HarmfulTrapCheck check(cache, x, y, range);
        MaNGOS::GameObjectListSearcher<HarmfulTrapCheck> searcher(gos, check);
        Cell::VisitGridObjects(x, y, map, searcher, range, true);

        for (GameObject* go : gos)
        {
            TrapHazardInfo const* info = cache.Find(go->GetEntry());
            // GameObject::Update: player within trap radius + both sizes (Object.cpp:1639).
            float const activation = info->activation + go->GetObjectBoundingRadius() + botSize;
            float const spell = info->spellRadius > 0.0f ? info->spellRadius + botSize : 0.0f;
            out.push_back({ go->GetPositionX(), go->GetPositionY(), go->GetPositionZ(),
                std::max(activation, spell) });
        }
    }

    // The one entry point for all three callers. Returns true and writes
    // outX/outY/outZ when the end point was moved; false = use the native
    // point unchanged. Cheap no-op when disabled.
    inline bool AdjustEndPoint(Player* bot, std::list<HazardPosition> const& memory,
        EndpointCache& cache, uint64 key, Point const& center, Point const& native,
        float ringAngle, float ringRadius, float maxFromCenter,
        float& outX, float& outY, float& outZ, Pick* outHow = nullptr)
    {
        if (!Enabled() || !bot)
            return false;

        time_t const now = time(nullptr);
        if (cache.Matches(key, center, native, memory.size(), now))
        {
            if (outHow)
                *outHow = cache.how;
            if (cache.how == Pick::NoHazard || cache.how == Pick::Original || cache.how == Pick::KeptOriginal)
                return false;
            outX = cache.chosen.x; outY = cache.chosen.y; outZ = cache.chosen.z;
            return true;
        }

        std::vector<Circle> hz;
        float const around = std::max(maxFromCenter, Dist2d(center, native));
        Collect(bot, memory, center.x, center.y, around, hz);

        float const margin = Margin();
        Result r;
        // Hysteresis: a previous answer for the same key that is still at
        // least margin/2 clear is kept, so small moves never flip it.
        // Only while the native point itself is still unsafe; with nothing
        // dangerous left the native point wins again.
        if (!hz.empty() && cache.valid && cache.key == key && Dist2d(cache.native, native) < 0.5f &&
            Clearance(native, hz, margin) < 0.0f &&
            Dist2d(cache.chosen, center) <= maxFromCenter && StillAcceptable(cache.chosen, hz, margin))
            r = { cache.chosen, cache.how, 0, Clearance(cache.chosen, hz, margin) };
        else
            r = SelectSafePoint(center, native, ringAngle, ringRadius, maxFromCenter, hz, margin);

        cache.valid = true; cache.key = key; cache.center = center; cache.native = native;
        cache.memorySize = memory.size(); cache.chosenAt = now; cache.chosen = r.p; cache.how = r.how;
        if (outHow)
            *outHow = r.how;

        if (r.how == Pick::NoHazard || r.how == Pick::Original || r.how == Pick::KeptOriginal)
            return false;

        if (sPlayerbotAIConfig.envHazardAvoidLog)
            Log::Instance().out(LOG_BOT_DIAG, "ENV_HAZARD_ENDPOINT bot=%s pick=%u key=%llu native=(%.2f,%.2f) end=(%.2f,%.2f) clearance=%.2f hazards=%u",
                bot->GetName(), uint32(r.how), (unsigned long long)key, native.x, native.y, r.p.x, r.p.y,
                r.clearance, uint32(hz.size()));

        outX = r.p.x; outY = r.p.y; outZ = r.p.z;
        return true;
    }
}
}
