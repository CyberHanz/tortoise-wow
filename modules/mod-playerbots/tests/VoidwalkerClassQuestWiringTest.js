// Wiring for CLASS_SPELL_GREY_PICKUP_20261121 and QUEST_RITUAL_SUMMON_20261121.
// Run: node modules/mod-playerbots/tests/VoidwalkerClassQuestWiringTest.js
// Pure rules: tests/VoidwalkerClassQuestTest.cpp.
const fs = require("fs");
const path = require("path");

const root = path.resolve(__dirname, "..");
const pb = (...p) => fs.readFileSync(path.join(root, "src", "playerbot", ...p), "utf8");

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return "";
    let i = text.indexOf("{", start) + 1, depth = 1;
    while (i < text.length && depth > 0) { if (text[i] === "{") depth++; else if (text[i] === "}") depth--; i++; }
    return text.slice(start, i);
}
const strip = (t) => t.replace(/\/\*[\s\S]*?\*\//g, "").replace(/\/\/.*$/gm, "");

const spellH = pb("ClassQuestSpellChain.h");
const ritualH = pb("QuestRitualSummon.h");
const qv = pb("strategy", "values", "QuestValues.cpp");
const qvH = pb("strategy", "values", "QuestValues.h");
const mgr = pb("TravelMgr.cpp");
const grey = pb("TestbotLevelingWiring.h");
const accept = pb("strategy", "actions", "AcceptQuestAction.cpp");
const choose = pb("strategy", "actions", "ChooseTravelTargetAction.cpp");
const mtt = pb("strategy", "actions", "MoveToTravelTargetAction.cpp");
const use = pb("strategy", "actions", "UseItemAction.cpp");

const spellMark = "CLASS_SPELL_GREY_PICKUP_20261121";
const ritualMark = "QUEST_RITUAL_SUMMON_20261121";
for (const [n, f] of [["ClassQuestSpellChain.h", spellH], ["TestbotLevelingWiring.h", grey],
    ["TravelMgr.cpp", mgr], ["QuestValues.cpp", qv]])
    expect(f.includes(spellMark), "grey marker in " + n);
for (const [n, f] of [["QuestRitualSummon.h", ritualH], ["QuestValues.cpp", qv], ["QuestValues.h", qvH], ["TravelMgr.cpp", mgr]])
    expect(f.includes(ritualMark), "ritual marker in " + n);

// Grey pickup: existing exceptions stay, the new one is the missing class spell.
const blocked = body(mgr, "bool TravelMgr::OrganicPickupBlockedForBot(");
expect(/HasRealPlayerMaster\(\)/.test(blocked), "real master still skips the grey pickup block");
expect(/FindQuestSlot\([^)]*\) < MAX_QUEST_LOG_SIZE/.test(blocked), "quests already in the log stay workable");
expect(/IsGreyQuestFor\(bot, quest\)/.test(blocked), "ordinary grey check remains");
const greyAt = blocked.indexOf("IsGreyQuestFor(bot, quest)");
const allowAt = blocked.indexOf("MissingClassSpellPickup(bot, quest)");
const blockAt = blocked.indexOf("return true;", allowAt);
expect(greyAt >= 0 && allowAt > greyAt && blockAt > allowAt, "missing class spell is the only grey-pickup exception");
expect(/IsOrganicPickupLevelBlocked\(/.test(blocked.slice(blockAt)), "level and elite blocks still run after the exception");
expect(/bot->CanTakeQuest\(/.test(accept), "quest log limit stays in CanTakeQuest");
expect(/if \(!testbotFilter \|\| target->IsForced\(\)\)/.test(choose), "an explicit player order still skips the grey travel filter");

const trip = body(grey, "inline char const* GreyQuestTripRefused");
const giverAt = trip.indexOf("if (giver && MissingClassSpellPickup(bot, quest))");
const judgeAt = trip.indexOf("JudgeGreyQuestTravel(true, cfg, true, giver, distance)");
const groupAt = trip.indexOf("GreyObjectiveTripAllowed");
expect(giverAt >= 0 && judgeAt > giverAt && groupAt > judgeAt, "giver exception, then the old grey trip rule, then the group exception");
expect(/GetRequiredClasses\(\) & bot->getClassMask\(\)/.test(body(grey, "inline bool MissingClassSpellPickup")), "pickup exception is this bot's class quest");
expect(/ForwardTaughtSpells\(/.test(grey), "taught spells come from the precomputed chain");
expect(/static std::unordered_map<uint32, std::vector<uint32>> const index/.test(qv), "class-spell chain is built once");
expect(!/GetQuestTemplates\(\)/.test(body(grey, "inline bool MissingClassSpellPickup")), "a pickup check does not walk quest templates");

// Ritual: registry once, circle from the event point, existing use path.
const build = body(qv, "RitualRegistry BuildRituals(");
expect(/SendEventId\(/.test(build) && /TempSummon\(/.test(build) && /KillObjective\(/.test(build), "registry requires focus, send-event and a matching summon");
expect(/GetSrcItemId\(\)/.test(build) && /ReqSourceId\[i\]/.test(build), "source item may be the quest's own item");
expect(/ITEM_SPELLTRIGGER_ON_USE|kOnUse/.test(build) || /OnUseSpell\(/.test(build), "only an on-use item spell");
expect(/SPELL_TARGET_TYPE_GAMEOBJECT/.test(build), "script target limits the circle entry when it exists");
expect(/GAMEOBJECT_TYPE_SPELL_FOCUS/.test(build), "without a script target, the focus id supplies entries");
expect(/static RitualRegistry registry = BuildRituals\(\)/.test(qv), "ritual registry is built once");
expect(!/DoGOData|FindNearest|GetGameObjectListWithEntry/.test(strip(body(qv, "bool ai::QuestRitualUsableAt("))), "usable-at does not scan the world");
expect(/byGo\.find\(goEntry\)/.test(body(qv, "bool ai::QuestRitualUsableAt(")), "usable-at is one hash lookup by entry");
expect(/ShouldUse\(/.test(body(qv, "bool ai::QuestRitualUsableAt(")), "use only while the kill is open and the item is carried");
expect(/PointIsCircle\(/.test(body(qv, "bool ai::QuestRitualTravelPointAllowed(")), "a travel point must be the chosen spawn");

const load = body(mgr, "void TravelMgr::LoadQuestTravelTable(");
expect(/QuestRitualBeginResolve\(\)/.test(load) && /QuestRitualNoteSpawn\(/.test(load) && /QuestRitualChooseCircles\(\)/.test(load), "circles are chosen once from the loaded spawns");
const noteAt = load.indexOf("QuestRitualNoteSpawn(");
const legacyAt = load.indexOf("Creating travel destinations.");
const legacyFilter = load.indexOf("QuestRitualTravelPointAllowed(", legacyAt);
const organicFilter = load.indexOf("QuestRitualTravelPointAllowed(", legacyFilter + 1);
expect(noteAt >= 0 && noteAt < legacyAt && legacyFilter > legacyAt && organicFilter > legacyFilter, "both point loops keep only the event's circle");
expect(/QuestRitualObjects\(/.test(body(qv, "EntryQuestRelationMap EntryQuestRelationMapValue::Calculate(")), "the circle entry is a quest objective destination");

const range = body(qv, "float ai::QuestUseRange(");
expect(/QuestRitualUsableAt\(bot, 0, objectEntry, 0, 0\.f, 0\.f, 0\.f, false, &reach\)/.test(range), "quest item range knows the circle entry");
expect(/SpellFocusOfObject\(objectEntry\) && IsOrganicTestbot\(bot\)/.test(range), "spell-focus item chain stays organic-only");
expect(/QuestLockKeyUsableAt\(bot, 0, objectEntry, &reach\)/.test(range), "lock-key range stays");
const canUse = body(qv, "bool CanUseItemOn::Calculate(");
const goBranch = canUse.slice(canUse.indexOf("else if (gameObject)"));
const iChain = goBranch.indexOf("QuestChainItemUsableAt(");
const iKey = goBranch.indexOf("QuestLockKeyUsableAt(");
const iRitual = goBranch.indexOf("QuestRitualUsableAt(");
const iSelf = goBranch.indexOf("SelfCastItemTargetsObject(");
const iRandom = goBranch.indexOf("return tryRandomCast;");
expect(iChain >= 0 && iKey > iChain && iRitual > iKey && iSelf > iRitual && iRandom > iSelf, "item use order: chain, key, ritual, self-cast, random");
const mttUse = body(mtt, "bool UseQuestItemAction::Execute(");
expect(/QuestUseRange\(bot, dest->GetEntry\(\)\)/.test(mttUse) && /"can use item on"/.test(mttUse) && /UseCarriedItem\(/.test(mttUse), "use quest item action unchanged");
expect(/TARGET_NONE \|\|/.test(body(use, "bool UseAction::UseItemInternal(")), "a no-target item spell still casts");

const added = strip([
    spellH, ritualH,
    body(grey, "inline bool MissingClassSpellPickup"),
    blocked.slice(blocked.indexOf(spellMark)),
    trip.slice(trip.indexOf(spellMark), trip.indexOf("JudgeGreyQuestTravel")),
    build, body(qv, "void ai::QuestRitualChooseCircles("),
    body(qv, "bool ai::QuestRitualUsableAt("),
    body(qv, "bool ai::QuestRitualTravelPointAllowed("),
    body(qv, "std::vector<uint32> const* ai::class_quest_spell::ForwardTaughtSpells("),
].join("\n"));
expect(!/\b(1685|1688|1689|1715|1471|1473|1478|1501|1504|1506|697|688|11520|7728|9221|9222|1131|1785|1787|92015|105576|37097|5676|6284|6928|7464)\b/.test(added), "no hardcoded quest, spell, item or object ids");
expect(!/\b(RewardQuest|learnSpell|LearnSpell|AddSpell|AutoLearnQuestSpells)\s*\(/.test(added), "no free spell and no free quest completion");
expect(!/WorldDatabase|PExecute|PQuery|CharacterDatabase/.test(added), "no SQL writes");
expect(!/DoGOData|FindNearestGameObject|GetGameObjectListWithEntry/.test(added), "no repeated world scan in the new rules");

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);
