
#include "playerbot/playerbot.h"
#include "BgAiMeasure.h" // AI_BATCH_PROFILE_20261105
#include "Value.h"
#include "playerbot/PerformanceMonitor.h"
#include "playerbot/ChatHelper.h"

using namespace ai;

std::string ObjectGuidCalculatedValue::Format()
{
    GuidPosition guid = GuidPosition(this->Calculate(), bot);
    return guid ? chat->formatGuidPosition(guid, bot) : "<none>";
}

std::string ObjectGuidListCalculatedValue::Format()
{
    std::ostringstream out; out << "{";
    std::list<ObjectGuid> guids = this->Calculate();
    for (std::list<ObjectGuid>::iterator i = guids.begin(); i != guids.end(); ++i)
    {
        GuidPosition guid = GuidPosition(*i, bot);
        out << chat->formatGuidPosition(guid,bot) << ",";
    }
    out << "}";
    return out.str();
}

std::string GuidPositionCalculatedValue::Format()
{
    std::ostringstream out;
    GuidPosition guidP = this->Calculate();
    return chat->formatGuidPosition(guidP,bot);
}

std::string GuidPositionListCalculatedValue::Format()
{
    std::ostringstream out; out << "{";
    std::list<GuidPosition> guids = this->Calculate();
    for (std::list<GuidPosition>::iterator i = guids.begin(); i != guids.end(); ++i)
    {
        GuidPosition guidP = *i;
        out << chat->formatGuidPosition(guidP,bot) << ",";
    }
    out << "}";
    return out.str();
}

std::string GuidPositionManualSetValue::Format()
{
    return chat->formatGuidPosition(value,bot);
}

Unit* UnitCalculatedValue::Get()
{
    time_t now = time(0);
    if (!lastCheckTime ||
        (checkInterval < 2 && (now - lastCheckTime > 0.1)) ||
        now - lastCheckTime >= checkInterval / 2)
    {
        lastCheckTime = now;

        // AI_ENGINE_BOOKKEEPING_20261108: the name is copied only for an active monitor/profiler.
        auto pmo = sPerformanceMonitor.startLazy(PERF_MON_VALUE, [this] { return AiNamedObject::getName(); }, ai);
        BgAi::ValueScope bgValue(BgAi::Current() ? AiNamedObject::getName() : std::string()); // AI_BATCH_PROFILE_20261105
        ai::engine_cost_diag::ValueCalc<UnitCalculatedValue> diagValue(this); // AI_ENGINE_COST_DIAG_20261108
        value = Calculate();
        m_guid = value ? value->GetObjectGuid() : ObjectGuid();
        return value;
    }

    // Cached read: resolve through the guid instead of following the old
    // pointer. If the object is gone this cleanly yields nullptr.
    value = m_guid.IsEmpty() ? nullptr : ai->GetUnit(m_guid);
    return value;
}

Unit* UnitCalculatedValue::LazyGet()
{
    if (!lastCheckTime)
        return Get();

    value = m_guid.IsEmpty() ? nullptr : ai->GetUnit(m_guid);
    return value;
}
