// GO_ITEM_TARGET_FIX_20261107: standalone test for GoItemTarget.h and a model
// of the target selection chain in UseAction::UseItemInternal (dest -> unit ->
// gameobject -> item -> self), with the flag values of THIS core
// (src/game/Database/DBCEnums.h) and of the compat shim. Spell/item/object
// numbers are TEST DATA from the world database: Plant Seeds 5206
// (Targets 0x4000, effect 59 OPEN_LOCK_ITEM, target A 23), Dried Seeds 5068,
// Bubbling Fissure 3737. The code has no ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/GoItemTargetTest.cpp
#include "playerbot/GoItemTarget.h"
#include <cstdint>
#include <cstdio>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;

// Core values (DBCEnums.h:131-148, SpellDefines.h:48) and the shim value.
constexpr std::uint32_t FLAG_UNIT = 0x2, FLAG_ITEM = 0x10, FLAG_DEST = 0x40, FLAG_OBJECT_UNK = 0x80;
constexpr std::uint32_t FLAG_GAMEOBJECT = 0x800;   // shim TARGET_FLAG_GAMEOBJECT == core TARGET_FLAG_OBJECT
constexpr std::uint32_t FLAG_LOCKED_SHIM = 0x100;  // shim TARGET_FLAG_LOCKED (unchanged)
constexpr std::uint32_t FLAG_UNK1 = 0x4000;        // core "opening object/lock"
constexpr std::uint32_t TARGET_UNIT_CASTER = 1, TARGET_GAMEOBJECT = 23, TARGET_GAMEOBJECT_ITEM = 26;

struct SpellRow { std::uint32_t targets; std::uint32_t effect[3]; std::uint32_t targetA[3]; std::uint32_t targetB[3]; };
enum class Pick { None, Dest, Unit, GameObject, Item, Self };

// Mirror of the branches in UseItemInternal after the GO fix. withFix=false
// is the old condition (mask only), to show the regression.
static Pick Select(SpellRow const& s, bool haveUnit, bool haveGo, bool goSpawned, bool haveItem, bool withFix)
{
    bool valid = false;
    Pick pick = Pick::None;
    std::uint32_t const targets = s.targets;
    if (targets & FLAG_DEST)
    {
        if (haveUnit) { pick = Pick::Dest; valid = true; }
        else if (haveGo && goSpawned) { pick = Pick::Dest; valid = true; }
    }
    if ((targets & FLAG_UNIT) && !valid && haveUnit) { pick = Pick::Unit; valid = true; }

    bool goEffect = false;
    if (withFix && haveGo)
        goEffect = go_item_target::HasGameObjectTargetEffect(s.effect, s.targetA, s.targetB, 3, TARGET_GAMEOBJECT);
    if (((targets & FLAG_GAMEOBJECT) || (targets & FLAG_LOCKED_SHIM) || goEffect) && !valid)
        if (haveGo && goSpawned) { pick = Pick::GameObject; valid = true; }

    if ((targets & FLAG_ITEM) && !valid && haveItem) { pick = Pick::Item; valid = true; }
    if (!valid) pick = Pick::Self;
    return pick;
}

int main()
{
    SpellRow const plantSeeds{ FLAG_UNK1, {59, 0, 0}, {TARGET_GAMEOBJECT, 0, 0}, {0, 0, 0} };

    // ---- the pure rule
    CHECK(go_item_target::HasGameObjectTargetEffect(plantSeeds.effect, plantSeeds.targetA, plantSeeds.targetB, 3, TARGET_GAMEOBJECT));
    {
        SpellRow b{ 0, {33, 0, 0}, {0, 0, 0}, {TARGET_GAMEOBJECT, 0, 0} };                  // target B counts too
        CHECK(go_item_target::HasGameObjectTargetEffect(b.effect, b.targetA, b.targetB, 3, TARGET_GAMEOBJECT));
        SpellRow self{ 0, {59, 0, 0}, {TARGET_UNIT_CASTER, 0, 0}, {0, 0, 0} };              // self cast
        CHECK(!go_item_target::HasGameObjectTargetEffect(self.effect, self.targetA, self.targetB, 3, TARGET_GAMEOBJECT));
        SpellRow empty{ 0, {0, 0, 0}, {TARGET_GAMEOBJECT, 0, 0}, {0, 0, 0} };               // no effect in that slot
        CHECK(!go_item_target::HasGameObjectTargetEffect(empty.effect, empty.targetA, empty.targetB, 3, TARGET_GAMEOBJECT));
        SpellRow goItem{ FLAG_UNK1, {59, 0, 0}, {TARGET_GAMEOBJECT_ITEM, 0, 0}, {0, 0, 0} }; // other target type
        CHECK(!go_item_target::HasGameObjectTargetEffect(goItem.effect, goItem.targetA, goItem.targetB, 3, TARGET_GAMEOBJECT));
        CHECK(!go_item_target::HasGameObjectTargetEffect(plantSeeds.effect, plantSeeds.targetA, plantSeeds.targetB, 3, 0));
        SpellRow second{ 0, {6, 59, 0}, {TARGET_UNIT_CASTER, TARGET_GAMEOBJECT, 0}, {0, 0, 0} }; // later effect
        CHECK(go_item_target::HasGameObjectTargetEffect(second.effect, second.targetA, second.targetB, 3, TARGET_GAMEOBJECT));
    }

    // ---- the bug: Targets 0x4000 does not hit the shim mask
    CHECK((FLAG_UNK1 & (FLAG_GAMEOBJECT | FLAG_LOCKED_SHIM)) == 0);
    CHECK(Select(plantSeeds, false, true, true, false, false) == Pick::Self);        // old code: self target

    // ---- 5206 on 3737 with 5068: the gameobject is the target
    CHECK(Select(plantSeeds, false, true, true, false, true) == Pick::GameObject);

    // ---- negatives
    CHECK(Select(plantSeeds, false, false, false, false, true) == Pick::Self);       // no GO given
    CHECK(Select(plantSeeds, false, true, false, false, true) == Pick::Self);        // GO not spawned
    {
        SpellRow selfSpell{ FLAG_UNK1, {59, 0, 0}, {TARGET_UNIT_CASTER, 0, 0}, {0, 0, 0} };
        CHECK(Select(selfSpell, false, true, true, false, true) == Pick::Self);      // GO given, no GO effect
        SpellRow unitSpell{ FLAG_UNIT, {2, 0, 0}, {6, 0, 0}, {0, 0, 0} };
        CHECK(Select(unitSpell, true, true, true, false, true) == Pick::Unit);       // unit spell keeps the unit
        SpellRow itemSpell{ FLAG_ITEM, {53, 0, 0}, {0, 0, 0}, {0, 0, 0} };
        CHECK(Select(itemSpell, false, true, true, true, true) == Pick::Item);       // item spell keeps the item
        SpellRow destSpell{ FLAG_DEST, {2, 0, 0}, {TARGET_GAMEOBJECT, 0, 0}, {0, 0, 0} };
        CHECK(Select(destSpell, false, true, true, false, true) == Pick::Dest);      // destination first, unchanged
        SpellRow unitGo{ FLAG_UNIT, {59, 0, 0}, {TARGET_GAMEOBJECT, 0, 0}, {0, 0, 0} };
        CHECK(Select(unitGo, true, true, true, false, true) == Pick::Unit);          // earlier valid unit target wins
        SpellRow objUnk{ FLAG_OBJECT_UNK, {33, 0, 0}, {0, 0, 0}, {0, 0, 0} };
        CHECK(Select(objUnk, false, true, true, false, true) == Pick::Self);         // mask alone is not a GO effect
    }

    // ---- old behaviour kept
    {
        SpellRow maskGo{ FLAG_GAMEOBJECT, {33, 0, 0}, {0, 0, 0}, {0, 0, 0} };
        CHECK(Select(maskGo, false, true, true, false, true) == Pick::GameObject);   // TARGET_FLAG_GAMEOBJECT
        CHECK(Select(maskGo, false, true, true, false, false) == Pick::GameObject);
        SpellRow maskLocked{ FLAG_LOCKED_SHIM, {33, 0, 0}, {0, 0, 0}, {0, 0, 0} };
        CHECK(Select(maskLocked, false, true, true, false, true) == Pick::GameObject); // shim LOCKED kept
        SpellRow selfOnly{ 0, {6, 0, 0}, {TARGET_UNIT_CASTER, 0, 0}, {0, 0, 0} };
        CHECK(Select(selfOnly, false, false, false, false, true) == Pick::Self);
    }

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
