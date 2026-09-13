#include "LootSkinRetention.h"
#include "playerbot/playerbot.h"

namespace ai
{
    bool ShouldKeepCorpseForSkinning(Creature* creature)
    {
        // UNIT_FLAG_SKINNABLE still set means this corpse has not been skinned yet,
        // regardless of whether its normal (item/gold) loot is exhausted. Loot's
        // IsLootedForAll()/creature->m_loot only track kill loot, so this is the one
        // extra fact the despawn decision in PlayerbotAI::AccelerateRespawn was missing.
        return creature && creature->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SKINNABLE);
    }
}
