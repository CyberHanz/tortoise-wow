// GEAR_WARRIOR_W2_20261026: unit test for the W2 gear fixes (organic TESTBOTs).
// Pure helpers from GearProgress.h plus a faithful model of the production chain
//   GetPlayerSpecName -> CalculateStatWeight (dps + prot delay limit) -> ItemStatWeight (W1 bonus)
//   -> QueryItemUsageForEquip (empty / occupied slot) -> RewardMultipleItem / SelectQuestRewardByGain
// The wiring test (GearWarriorW2WiringTest.js) checks that production code matches this model.
// Fixtures are real item_template / weightscale rows (read-only SELECT 2026-10-26):
//   80 Soft Fur-lined Shoes  cloth   q1 ilvl5 armor 7  (quest 33 choice 1)
//   6070 Wolfskin Bracers    leather q1 ilvl5 armor 15 (quest 33 choice 2)
//   40 Recruit's Boots       misc    q1 ilvl1 armor 0  (worn feet)
//   25 Worn Shortsword 1900 1-3, 5580 Militia Hammer 2300 3-6, 1161 Militia Shortsword 2500 3-7
//   scale 1 arms: str 4 agi 2 mledps 28 ; scale 3 prot: sta 6 str 7 agi 4 block 3 mledps 28
#include "src/playerbot/GearProgress.h"
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

using namespace ai::gear_progress;

static int g_pass = 0, g_fail = 0;
#define CHECK(c) do { if (c) { ++g_pass; std::printf("PASS %s:%d %s\n", __FILE__, __LINE__, #c); } else { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

enum { CLOTH = 1, LEATHER = 2, MAIL = 3, PLATE = 4, MISC = 0 };
enum Usage { NONE, EQUIP, BAD_EQUIP };

struct Item { std::uint32_t id; bool weapon; std::uint32_t sub; std::uint32_t q; std::uint32_t ilvl; std::int32_t armor; std::uint32_t delay, dmin, dmax; };
struct Bot { bool organic; std::uint32_t level; bool talents; };

static Item const Shoes80{80, false, CLOTH, 1, 5, 7, 0, 0, 0};
static Item const Bracers6070{6070, false, LEATHER, 1, 5, 15, 0, 0, 0};
static Item const Boots40{40, false, MISC, 1, 1, 0, 0, 0, 0};
static Item const Worn25{25, true, 7, 1, 2, 0, 1900, 1, 3};
static Item const Hammer5580{5580, true, 4, 1, 5, 0, 2300, 3, 6};
static Item const Sword1161{1161, true, 7, 1, 5, 0, 2500, 3, 7};

// GetPlayerSpecName for a warrior (AiFactory default tab 2 below L10 / without talents)
static std::string SpecName(Bot const& b, bool w2)
{
    int const tab = 2; // default tab, and the talented fixtures are prot-talented
    std::string spec = "prot";
    if (w2 && tab == 2 && UseLevelingWarriorGearSpec(b.organic, b.level, b.talents))
        spec = "arms";
    return spec;
}

// CalculateStatWeight subset: items here have no stats; weapons only weigh mledps 28.
static std::uint32_t CalcWeight(std::string const& spec, Item const& it, bool preciseDps)
{
    std::uint32_t w = 0;
    if (it.weapon && it.delay)
    {
        float const dps = (it.dmin + it.dmax) / (float)(it.delay / 1000.0f) / 2;
        if (preciseDps)
            w += PreciseDpsWeight(28, dps);
        else
            w += 28 * std::uint32_t(dps);
    }
    if (spec == "prot" && it.weapon && it.delay > 2300) // spec 3 limit (RandomItemMgr.cpp:2069)
        return 0;
    return w;
}

// ItemStatWeight: base weight (+F4 precise dps for organic) + W1 leveling bonus.
static std::uint32_t StatWeight(Bot const& b, Item const& it, bool w2)
{
    std::string const spec = SpecName(b, w2);
    std::uint32_t w = CalcWeight(spec, it, w2 && b.organic);
    if (b.organic && b.level < kMaxLevel)
        w += LevelingBonus(b.level, it.armor, 0, 0, false);
    return w;
}

static bool ArmorAllowed(std::string const& spec, Item const& it)
{
    if (spec == "arms" || spec == "fury") return it.sub == LEATHER || it.sub == MAIL || it.sub == PLATE;
    return it.sub == MAIL || it.sub == PLATE;
}

// QueryItemUsageForEquip, after CanUseItem/CanEquipItem.
static Usage QueryUsage(Bot const& b, Item const& it, Item const* old, bool w2)
{
    std::string const spec = SpecName(b, w2);
    std::uint32_t const sw = StatWeight(b, it, w2);
    bool shouldEquip = sw > 0;
    bool const specWeaponRule = b.level >= 10 && b.talents;
    if (!it.weapon && !ArmorAllowed(spec, it)) shouldEquip = false;   // 1181
    if (!sw && !(it.armor > 0) && !it.weapon) return NONE;            // 1203 contributes-nothing guard (simplified)
    if (!old)
    {
        if (w2)
            if (!shouldEquip) shouldEquip = EmptySlotShouldEquip(shouldEquip, LevelingEquipRuleApplies(b.organic, b.level), sw > 0, specWeaponRule && it.weapon);
        return shouldEquip ? EQUIP : BAD_EQUIP;
    }
    std::uint32_t const ow = StatWeight(b, *old, w2);
    if (sw > 0 && ow > 0) shouldEquip = sw >= ow;
    else shouldEquip = it.q >= old->q && it.ilvl > old->ilvl;
    bool const isBetter = sw > ow || (sw == ow && it.ilvl > old->ilvl);
    if (shouldEquip && isBetter && (it.weapon || old->sub <= it.sub)) return EQUIP;
    if (!shouldEquip && !isBetter) return NONE;
    return BAD_EQUIP;
}

struct Cand { std::uint32_t index; int tier; std::int64_t statGain, valueGain, physGain; };

// SelectQuestRewardByGain (TalkToQuestGiverAction.cpp 330-365)
static std::uint32_t Select(std::vector<Cand> const& c)
{
    Cand const* best = nullptr;
    for (auto const& x : c)
    {
        if (!best) { best = &x; continue; }
        if (x.tier != best->tier) { if (x.tier > best->tier) best = &x; continue; }
        if (x.statGain != best->statGain) { if (x.statGain > best->statGain) best = &x; continue; }
        if (x.valueGain != best->valueGain) { if (x.valueGain > best->valueGain) best = &x; continue; }
        if (x.physGain != best->physGain) { if (x.physGain > best->physGain) best = &x; continue; }
    }
    return best ? best->index : 0;
}

static Cand MakeCand(std::uint32_t idx, Bot const& b, Item const& it, Item const* old, bool w2)
{
    Usage const u = QueryUsage(b, it, old, w2);
    Cand c{idx, u == EQUIP ? 2 : (u == BAD_EQUIP ? 1 : -1), 0, 0, 0};
    std::int64_t const ow = old ? StatWeight(b, *old, w2) : 0;
    c.statGain = std::int64_t(StatWeight(b, it, w2)) - ow;
    c.valueGain = std::int64_t(it.ilvl + 5 * it.q) - (old ? std::int64_t(old->ilvl + 5 * old->q) : 0);
    c.physGain = it.armor - (old ? old->armor : 0);
    return c;
}

static std::uint32_t Quest33(Bot const& b, bool w2, bool feetEmpty, bool wristJunk)
{
    static Item const WristJunk{1, false, MISC, 0, 1, 0, 0, 0, 0};
    std::vector<Cand> c;
    Cand a = MakeCand(0, b, Shoes80, feetEmpty ? nullptr : &Boots40, w2);
    Cand d = MakeCand(1, b, Bracers6070, wristJunk ? &WristJunk : nullptr, w2);
    if (a.tier >= 0) c.push_back(a);
    if (d.tier >= 0) c.push_back(d);
    return Select(c);
}

int main()
{
    Bot const org8{true, 8, false}, org9{true, 9, false}, rnd8{false, 8, false};
    Bot const org12NoTal{true, 12, false};

    // F1 helpers
    CHECK(DefaultSpecOnly(1, false));
    CHECK(DefaultSpecOnly(9, true));
    CHECK(DefaultSpecOnly(15, false));
    CHECK(!DefaultSpecOnly(10, true));
    CHECK(UseLevelingWarriorGearSpec(true, 8, false));
    CHECK(!UseLevelingWarriorGearSpec(false, 8, false));       // RNDBOT unchanged
    CHECK(!UseLevelingWarriorGearSpec(true, 12, true));        // real spec unchanged
    CHECK(SpecName(org8, false) == "prot");
    CHECK(SpecName(org8, true) == "arms");
    CHECK(SpecName(org12NoTal, true) == "arms");
    CHECK(SpecName(rnd8, true) == "prot");
    Bot const org12Prot{true, 12, true};
    CHECK(SpecName(org12Prot, true) == "prot");                // real prot unchanged
    CHECK(StatWeight(org12Prot, Sword1161, true) == 0);        // F3: prot delay limit kept

    // F2 helpers
    CHECK(LevelingEquipRuleApplies(true, 19));
    CHECK(!LevelingEquipRuleApplies(true, 20));
    CHECK(!LevelingEquipRuleApplies(false, 5));
    CHECK(EmptySlotShouldEquip(true, false, false, false));
    CHECK(EmptySlotShouldEquip(false, true, true, false));
    CHECK(!EmptySlotShouldEquip(false, true, true, true));     // real spec weapon rule kept
    CHECK(!EmptySlotShouldEquip(false, false, true, false));   // RNDBOT / L20+ unchanged
    CHECK(!EmptySlotShouldEquip(false, true, false, false));   // zero weight (cosmetic) unchanged
    // empty slot never worse than replacing junk (arms: cloth not whitelisted)
    CHECK(QueryUsage(org8, Shoes80, nullptr, true) == EQUIP);
    CHECK(QueryUsage(org8, Shoes80, &Boots40, true) == EQUIP);
    CHECK(QueryUsage(org8, Shoes80, nullptr, false) == BAD_EQUIP);   // old: cloth empty slot BAD
    CHECK(QueryUsage(org8, Bracers6070, nullptr, false) == BAD_EQUIP); // old: prot, leather BAD
    CHECK(QueryUsage(org8, Bracers6070, nullptr, true) == EQUIP);
    CHECK(QueryUsage(rnd8, Bracers6070, nullptr, true) == BAD_EQUIP);  // RNDBOT unchanged

    // F3: prot delay limit no longer hits default organic warriors
    CHECK(CalcWeight("prot", Sword1161, false) == 0);
    CHECK(StatWeight(org8, Sword1161, false) == 0);
    CHECK(StatWeight(org8, Sword1161, true) == 56);
    CHECK(StatWeight(rnd8, Sword1161, true) == 0);                 // RNDBOT unchanged
    CHECK(CalcWeight("prot", Hammer5580, false) == 28);             // 2300 not limited

    // F4: dps decimals
    CHECK(PreciseDpsWeight(28, 1.0526316f) == 29);
    CHECK(PreciseDpsWeight(28, 1.9565217f) == 55);
    CHECK(PreciseDpsWeight(28, 2.0f) == 56);
    CHECK(PreciseDpsWeight(0, 2.0f) == 0);
    CHECK(PreciseDpsWeight(-5, 2.0f) == 0);
    CHECK(PreciseDpsWeight(28, 0.0f) == 0);
    CHECK(PreciseDpsWeight(2000000000, 1e9f) == 0xFFFFFFFFu);
    CHECK(StatWeight(org8, Worn25, false) == 28 && StatWeight(org8, Hammer5580, false) == 28); // old: tie
    CHECK(StatWeight(org8, Worn25, true) == 29 && StatWeight(org8, Hammer5580, true) == 55);
    CHECK(StatWeight(rnd8, Hammer5580, true) == 28);               // RNDBOT unchanged

    // F5: quest 33 (80 vs 6070), worn Recruit's Boots, empty wrist
    std::uint32_t const old8 = Quest33(org8, false, false, false);
    std::uint32_t const new8 = Quest33(org8, true, false, false);
    std::uint32_t const new9 = Quest33(org9, true, false, false);
    std::printf("quest33 L8 organic: old=%s new=%s; L9 new=%s\n", old8 ? "6070" : "80", new8 ? "6070" : "80", new9 ? "6070" : "80");
    CHECK(old8 == 0);          // the proven bug: 80 picked
    CHECK(new8 == 1);          // 6070
    CHECK(new9 == 1);
    CHECK(Quest33(rnd8, true, false, false) == 0);           // RNDBOT unchanged
    // generic: both slots empty / both occupied by junk -> the real upgrade (more armor) wins
    CHECK(Quest33(org8, true, true, false) == 1);
    CHECK(Quest33(org8, true, false, true) == 1);
    // statGain numbers (W1 bonus: armor/2 at full phase)
    Cand const c80 = MakeCand(0, org8, Shoes80, &Boots40, true);
    Cand const c6070 = MakeCand(1, org8, Bracers6070, nullptr, true);
    CHECK(c80.tier == 2 && c80.statGain == 3);
    CHECK(c6070.tier == 2 && c6070.statGain == 7);
    Cand const o6070 = MakeCand(1, org8, Bracers6070, nullptr, false);
    CHECK(o6070.tier == 1 && o6070.statGain == 7);   // old: higher gain but BAD tier

    std::printf("GearWarriorW2Test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
