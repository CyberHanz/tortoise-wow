/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSAMEINSTANCE_H
#define _PLAYERBOT_DCSAMEINSTANCE_H

#include "Object.h"

class Map;

// "Is this object in the SAME copy of the dungeon as me?" This is the predicate
// the group walks in this module actually mean. The idea is from
// quadseven/mod-dungeon-clear 05ad422, adapted to this core.
//
// A map-id compare (`member->GetMapId() == bot->GetMapId()`) is NOT that test.
// A groupmate in another instance of the same dungeon shares the map id but is
// on a different Map object, and that Map is updated by a different map-update
// worker. Reading its attacker set or its bot AI values from here, or writing
// its MotionMaster, combat, speed or position, touches an object owned by
// another thread. A position read gives a meaningless distance: two copies of
// one map overlap in coordinate space. Leader election (DcLeaderSignal) already
// compares the Map object for exactly this reason.
//
// This core's own form of the test is WorldObject::IsInMap:
//     IsInWorld() && obj->IsInWorld() && GetMap() == obj->GetMap()
// That is used here with FindMap() instead of GetMap(). GetMap() ASSERTs on a
// null m_currMap, and the objects this guards against are the ones that can be
// leaving the world while we look.
//
// OWNERSHIP RULE: pass the object this thread is updating (the bot, or a leader
// already validated with this predicate) as `self`. The only thing read from
// `other` before the verdict is its in-world flag and Map pointer. The pointer
// is compared, never dereferenced. On true, `other` is on our Map and is served
// by the same map-update context, so reading it and acting on it are ours to
// do. On false, `other` must be neither read further nor written.
inline bool DcSameInstance(WorldObject const* self, WorldObject const* other)
{
    if (!self || !other)
        return false;
    if (self == other)
        return true;
    if (!self->IsInWorld() || !other->IsInWorld())
        return false;
    Map const* const map = self->FindMap();
    return map && map == other->FindMap();
}

#endif  // _PLAYERBOT_DCSAMEINSTANCE_H
