/*
 * Copyright (C) 2005-2011 MaNGOS <http://getmangos.com/>
 * Copyright (C) 2009-2011 MaNGOSZero <https://github.com/mangos/zero>
 * Copyright (C) 2011-2016 Nostalrius <https://nostalrius.org>
 * Copyright (C) 2016-2017 Elysium Project <https://github.com/elysium-project>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#ifndef MANGOS_DYNAMIC_EXTRA_SPAWN_H
#define MANGOS_DYNAMIC_EXTRA_SPAWN_H

#include "Platform/Define.h"

#include <vector>

class Map;

// Map-owner population of temporary ordinary creatures. Does not replace
// Creature::ApplyDynamicRespawnDelay or its respawn floor.
//
// Map::SummonCreature builds a TemporarySummon of the same creature_template.
// Kill credit (Player::KilledMonsterCredit) matches the template entry, so a
// copy of entry 1984 or 2031 credits the same kill objective as the static
// spawn. Loot and skinning also come from the template (Unit::Kill FillLoot,
// Creature::SetDeathState skinning flag). TEMPSUMMON_DEAD_DESPAWN removes the
// summon only after the corpse has already decayed, and corpses are never
// force-removed here, so loot and skinning keep the normal corpse window.
void BuildDynamicExtraSpawnCache();

class DynamicExtraSpawn
{
    public:
        void Update(Map* map, uint32 diff);

    private:
        struct Record
        {
            uint64 guid = 0;
            uint32 entry = 0;
            uint32 areaId = 0;
            uint32 spawnedAtMs = 0;
        };

        uint32 m_timer = 0;
        bool m_started = false;
        std::vector<Record> m_records;
};

#endif
