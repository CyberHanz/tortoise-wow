#pragma once

#include "playerbot/PlayerbotAIAware.h"
#include "Action.h"
#include "Value.h"
#include "NamedObjectContext.h"
#include "playerbot/AiValueKey.h" // AI_VALUE_LOOKUP_20261113
#include "Strategy.h"
#include <set>
#include <atomic>
#include <string_view>

#include "playerbot/BotSlots.h"
namespace ai
{
    class UntypedValue;
    template<class T> class Value;
}

namespace ai
{
    class AiObjectContext : public PlayerbotAIAware
    {
    public:
        AiObjectContext(PlayerbotAI* ai);
        virtual ~AiObjectContext() {}

    public:
        virtual Strategy* GetStrategy(const std::string& name) { return strategyContexts.GetObject(name, ai); }
        virtual std::set<std::string> GetSiblingStrategy(const std::string& name) { return strategyContexts.GetSiblings(name); }
        virtual Trigger* GetTrigger(const std::string& name) { return triggerContexts.GetObject(name, ai); }
        virtual Action* GetAction(const std::string& name) { return actionContexts.GetObject(name, ai); }
        virtual UntypedValue* GetUntypedValue(const std::string& name) { return valueContexts.GetObject(name, ai); }

        template<class T>
        Value<T>* GetValue(const std::string& name)
        {
            return dynamic_cast<Value<T>*>(GetUntypedValue(name));
        }

        // AI_VALUE_LOOKUP_20261113: the qualified key "name::param" is built
        // in one allocation (AiValueKey.h) instead of a temporary copy of the
        // name plus two appends, and a string literal name or param no longer
        // becomes a temporary std::string first. An int32 param is formatted
        // with std::to_chars instead of a std::ostringstream; the digits are
        // the same (classic formatting, '-' for negatives, no grouping).
        // The key is still looked up through the virtual GetUntypedValue, so
        // overrides, lazy creation and the dynamic_cast are unchanged.
        template<class T>
        Value<T>* GetValue(std::string_view name, std::string_view param)
        {
            return GetValue<T>(value_key::Qualified(name, param));
        }

        template<class T>
        Value<T>* GetValue(std::string_view name, int32 param)
        {
            return GetValue<T>(value_key::Qualified(name, param));
        }

        bool HasValue(const std::string& name)
        {
            return valueContexts.IsCreated(name);
        }

        bool HasValue(std::string_view name, std::string_view param)
        {
            return HasValue(value_key::Qualified(name, param));
        }

        bool HasValue(std::string_view name, int32 param)
        {
            return HasValue(value_key::Qualified(name, param));
        }


        std::set<std::string> GetValues()
        {
            return valueContexts.GetCreated();
        }

        size_t GetCreatedStrategyCount() const { return strategyContexts.GetCreatedCount(); }
        size_t GetCreatedActionCount() const { return actionContexts.GetCreatedCount(); }
        size_t GetCreatedTriggerCount() const { return triggerContexts.GetCreatedCount(); }
        size_t GetCreatedValueCount() const { return valueContexts.GetCreatedCount(); }
        size_t GetEstimatedCacheBytes() const
        {
            return strategyContexts.GetEstimatedCreatedBytes() + actionContexts.GetEstimatedCreatedBytes() +
                triggerContexts.GetEstimatedCreatedBytes() + valueContexts.GetEstimatedCreatedBytes();
        }

        void GetSupportedStrategies(std::set<std::string>& strategies)
        {
            return strategyContexts.GetSupportedKeys(strategies);
        }

        void GetSupportedTriggers(std::set<std::string>& triggers)
        {
            return strategyContexts.GetSupportedKeys(triggers);
        }

        void GetSupportedActions(std::set<std::string>& actions)
        {
            return actionContexts.GetSupportedKeys(actions);
        }

        void GetSupportedValues(std::set<std::string>& values)
        {
            return valueContexts.GetSupportedKeys(values);
        }

        void ClearValues(std::string findName = "");

        size_t ClearExpiredValues(std::string findName = "", uint32 interval = 0);
        static uint64 GetExpiredValuesReleased();

        std::string FormatValues(std::string findName = "");

    public:
        virtual void Update();
        virtual void Reset();
        virtual void AddShared(NamedObjectContext<UntypedValue>* sharedValues)
        {
            valueContexts.Add(sharedValues);
        }
        // Siblings of the value form above. OWNERSHIP FOLLOWS THE FLAG: the
        // receiving NamedObjectContextList deletes every added context whose
        // IsShared() is false, so pass a fresh per-bot instance (usual case),
        // or construct the context with shared=true if one instance really is
        // handed to many bots. Grown for module-provided strategies (dungeon
        // clear); the alternative was reaching into these protected lists.
        virtual void AddShared(NamedObjectContext<Strategy>* shared) { strategyContexts.AddFront(shared); }
        virtual void AddShared(NamedObjectContext<Action>* shared) { actionContexts.AddFront(shared); }
        virtual void AddShared(NamedObjectContext<Trigger>* shared) { triggerContexts.AddFront(shared); }
        std::list<std::string> Save();
        void Load(std::list<std::string> data);

        std::vector<std::string> performanceStack;
    private:
        static std::atomic<uint64> expiredValuesReleased;
    protected:
        NamedObjectContextList<Strategy> strategyContexts;
        NamedObjectContextList<Action> actionContexts;
        NamedObjectContextList<Trigger> triggerContexts;
        NamedObjectContextList<UntypedValue> valueContexts;
    };
}


#define AI_VALUE(type, name) context->GetValue<type>(name)->Get()
#define AI_VALUE2(type, name, param) context->GetValue<type>(name, param)->Get()

#define AI_VALUE_SAFE(type, name) context->GetValue<type>(name) ? context->GetValue<type>(name)->Get() : type()
#define AI_VALUE2_SAFE(type, name, param) context->GetValue<type>(name, param) ? context->GetValue<type>(name, param)->Get() : type()

#define AI_VALUE_LAZY(type, name) context->GetValue<type>(name)->LazyGet()
#define AI_VALUE2_LAZY(type, name, param) context->GetValue<type>(name, param)->LazyGet()

#define HAS_AI_VALUE(name) context->HasValue(name)
#define HAS_AI_VALUE2(name, param) context->HasValue(name, param)
#define AI_VALUE_EXISTS(type, name, emptyval) (HAS_AI_VALUE(name) ? AI_VALUE(type, name) : emptyval)
#define AI_VALUE2_EXISTS(type, name, param, emptyval) (HAS_AI_VALUE2(name, param) ? AI_VALUE2(type, name, param) : emptyval)

#define SET_AI_VALUE(type, name, value) context->GetValue<type>(name)->Set(value)
#define SET_AI_VALUE2(type, name, param, value) context->GetValue<type>(name, param)->Set(value)
#define RESET_AI_VALUE(type, name) context->GetValue<type>(name)->Reset()
#define RESET_AI_VALUE2(type, name, param) context->GetValue<type>(name, param)->Reset()

#define PAI_VALUE(type, name) GetBotAI(player)->GetAiObjectContext()->GetValue<type>(name)->Get()
#define PAI_VALUE2(type, name, param) GetBotAI(player)->GetAiObjectContext()->GetValue<type>(name, param)->Get()
#define SET_PAI_VALUE(type, name, value) GetBotAI(player)->GetAiObjectContext()->GetValue<type>(name)->Set(value)
#define SET_PAI_VALUE2(type, name, param, value) GetBotAI(player)->GetAiObjectContext()->GetValue<type>(name, param)->Set(value)
#define PHAS_AI_VALUE(name) GetBotAI(player)->GetAiObjectContext()->HasValue(name)
#define PHAS_AI_VALUE2(name, param) GetBotAI(player)->GetAiObjectContext()->HasValue(name, param)
#define MAI_VALUE(type, name) GetBotAI(master)->GetAiObjectContext()->GetValue<type>(name)->Get()
#define MAI_VALUE2(type, name, param) GetBotAI(master)->GetAiObjectContext()->GetValue<type>(name, param)->Get()

#define GAI_VALUE(type, name) sSharedObjectContext.GetValue<type>(name)->Get()
#define GAI_VALUE2(type, name, param) sSharedObjectContext.GetValue<type>(name, param)->Get()
#define SET_GAI_VALUE(type, name, value) sSharedObjectContext.GetValue<type>(name)->Set(value)
#define SET_GAI_VALUE2(type, name, param, value) sSharedObjectContext.GetValue<type>(name, param)->Set(value)

#define MEM_AI_VALUE(type, name) dynamic_cast<MemoryCalculatedValue<type>*>(context->GetUntypedValue(name))
#define LOG_AI_VALUE(type, name) dynamic_cast<LogCalculatedValue<type>*>(context->GetUntypedValue(name))
