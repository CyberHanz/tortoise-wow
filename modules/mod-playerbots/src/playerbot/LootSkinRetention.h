#pragma once

class Creature;

namespace ai
{
    // True if a creature corpse whose normal (item/gold) loot has been fully taken
    // must still be kept alive because it has not yet been skinned.
    bool ShouldKeepCorpseForSkinning(Creature* creature);
}
