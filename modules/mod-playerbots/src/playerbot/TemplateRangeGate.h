#pragma once

// TEMPLATE_RANGE_C1_20261025: per-bot access to the template data above the
// legacy RNDBOT threshold (see TemplateRange.h). Organic TESTBOTs get the
// legacy list plus the extension; every other bot gets the unchanged legacy
// value, so RNDBOT data and behaviour stay exactly as before.

#include <list>
#include "playerbot/TemplateRange.h"

class Player;

namespace ai
{
namespace template_range
{
    // Organic TESTBOT account (same rule as PlayerTravelInfo::IsOrganic).
    bool SeesTemplateExtension(Player* bot);

    // "item drop list" / "item drop list full"
    std::list<int32_t> ItemDropSources(Player* bot, uint32_t itemId);
    // "entry loot list" / "entry loot list full"
    std::list<uint32_t> EntryLootItems(Player* bot, int32_t entry);
    // "item vendor list" / "item vendor list full"
    std::list<int32_t> ItemVendorSources(Player* bot, uint32_t itemId);
}
}
