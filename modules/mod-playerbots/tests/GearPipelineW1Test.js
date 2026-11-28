// GEAR_PIPELINE_W1_20261124
// Execute the production planner and equip-pass bodies after mechanical C++
// type/namespace adaptation. Native inventory is a small failure-injectable
// fixture, not a gameplay/persistence simulation. No copied upgrade algorithm.
const fs = require('fs');
const path = require('path');
const assert = require('assert/strict');
const root = path.resolve(__dirname, '../../..');
const read = p => fs.readFileSync(path.join(root, p), 'utf8');
const pb = 'modules/mod-playerbots/src/playerbot/';
const usage = read(pb + 'strategy/values/ItemUsageValue.cpp');
const equip = read(pb + 'strategy/actions/EquipAction.cpp');
const core = read('src/game/Objects/Player.cpp');
function body(text, signature) {
    const start = text.indexOf(signature);
    assert(start >= 0, signature);
    let a = text.indexOf('{', start), i = a + 1, depth = 1;
    // These bodies contain no braces in strings apart from the error text.
    while (depth && i < text.length) { if (text[i] === '{') depth++; if (text[i] === '}') depth--; i++; }
    return text.slice(a + 1, i - 1);
}
const constants = {};
for (const [i, name] of ['HEAD','NECK','SHOULDERS','BODY','CHEST','WAIST','LEGS','FEET','WRISTS','HANDS','FINGER1','FINGER2','TRINKET1','TRINKET2','BACK','MAINHAND','OFFHAND','RANGED','TABARD'].entries())
    constants['EQUIPMENT_SLOT_' + name] = i;
let next = 100;
for (const name of ['NON_EQUIP','HEAD','NECK','SHOULDERS','BODY','CHEST','ROBE','WAIST','LEGS','FEET','WRISTS','HANDS','FINGER','TRINKET','CLOAK','WEAPON','2HWEAPON','WEAPONMAINHAND','WEAPONOFFHAND','SHIELD','HOLDABLE','RANGED','THROWN','RANGEDRIGHT','RELIC','TABARD','AMMO']) constants['INVTYPE_' + name] = next++;
Object.assign(constants, {NULL_SLOT:255, INVENTORY_SLOT_BAG_0:255, ITEM_CLASS_ARMOR:4, ITEM_CLASS_WEAPON:2,
    EQUIP_ERR_OK:0, ITEM_FLAG_UNIQUE_EQUIPPED:1, UNIT_STAT_STUNNED:1, UNIT_STAT_PENDING_STUNNED:2,
    ITEM_FIELD_MAXDURABILITY:1, ITEM_FIELD_DURABILITY:2});
const C = constants;
const ItemUsage = Object.fromEntries(['NONE','EQUIP','BAD_EQUIP','BROKEN_EQUIP'].map((s,i)=>['ITEM_USAGE_'+s,i]));
const ForceItemUsage = {FORCE_USAGE_NONE:0, FORCE_USAGE_KEEP:1, FORCE_USAGE_EQUIP:2,FORCE_USAGE_GREED:3,FORCE_USAGE_NEED:4,FORCE_USAGE_BAG:5};
const registry = new Map();
class ItemQualifier {
    constructor(value) { this.item = typeof value === 'number' ? null : value; this.proto = this.item ? this.item.GetProto() : registry.get(value); }
    GetProto() { return this.proto; }
    GetQualifier() { return this.item ? String(this.item.guid) : String(this.proto.ItemId); }
    same(other) { return this.proto.ItemId === other.proto.ItemId && (this.item?.bonus || 0) === (other.item?.bonus || 0); }
}
class GearEquipPlan { constructor() { this.usage = 0; this.slot = 255; this.partner = null; this.before = emptyScore(); this.after = emptyScore(); } }
const emptyScore = () => ({weight:0,quality:0,level:0});
const gear_pipeline = {};
// The ordering itself is adapted from the production header as well.
const scoreHeader = read(pb + 'GearPipeline.h');
function adapt(s) {
    return s.replace(/\/\/[^\n]*/g, '').replace(/->/g,'.').replace(/\bnullptr\b/g,'null')
        .replace(/\bstd::uint64_t\b|\bstd::uint32_t\b/g,'Number').replace(/\bint64\(/g,'Number(')
        .replace(/gear_pipeline::/g,'gear_pipeline.').replace(/gear_progress::/g,'gear_progress.').replace(/ItemUsage::/g,'ItemUsage.').replace(/ForceItemUsage::/g,'ForceItemUsage.')
        .replace(/\bItemQualifier\((\w+)\) == qualifier/g,'new ItemQualifier($1).same(qualifier)')
        .replace(/\bItemQualifier\(([^()]*)\)/g,'new ItemQualifier($1)')
        .replace(/\bnew new /g,'new ')
        .replace(/ItemQualifier (\w+)\((\w+)\);/g,'let $1 = new ItemQualifier($2);')
        .replace(/gear_pipeline\.Score\{\}/g,'emptyScore()')
        .replace(/GearEquipPlan (\w+);/g,'let $1 = new GearEquipPlan();')
        .replace(/std::(?:vector<uint8>|list<Item\*>) (\w+);/g,'let $1 = [];')
        .replace(/std::list<Item\*> (\w+) =/g,'let $1 =')
        .replace(/std::list<Item\*> const (\w+) =/g,'let $1 =')
        .replace(/std::unordered_map<Item\*, uint32> weights;/g,'let weights = new Map();')
        .replace(/FindAllItemVisitor visitor;/g,'let visitor = new FindAllItemVisitor();')
        .replace(/\b(?:ItemPrototype const\s*\*|PlayerbotAI\*|AiObjectContext\*|Item\s*\*|uint32|uint64|uint8|uint16|bool|int64|int|ObjectGuid|std::string|gear_pipeline\.Score|GearEquipPlan|ItemUsage|InventoryResult|ForceItemUsage)\s+(?:const\s+)?(\w+)\s*=/g,'let $1 =')
        .replace(/auto (\w+) = \[&\]\(([^)]*)\)/g, (_,n,args)=>'let '+n+' = ('+args.replace(/ItemPrototype const\* |Item\* |uint8 /g,'')+') =>')
        .replace(/for \(Item\* (\w+) : ([^\n]+)\)/g,'for (let $1 of $2)')
        .replace(/for \(uint8 (\w+) : ([^\n]+)\)/g,'for (let $1 of $2)')
        .replace(/\*handItems/g,'handItems').replace(/\.push_back\(/g,'.push(')
        .replace(/\bObjectGuid\(\)/g,'null').replace(/IterateItemsMask::ITERATE_ITEMS_IN_BAGS/g,'0')
        .replace(/\bAI_VALUE2\(std::list<Item\*>, "inventory items", ChatHelper::formatItem\(qualifier\)\)/g,'bot.bags')
        .replace(/\bAI_VALUE2\(std::list<Item\*>, "inventory items", lookup\)/g,'bot.bags')
        .replace(/AI_VALUE2_EXISTS\(ForceItemUsage, "force item usage", worn.GetEntry\(\), ForceItemUsage.FORCE_USAGE_NONE\)/g,'(worn.forced ? 2 : 0)')
        .replace(/AI_VALUE2_EXISTS\(ForceItemUsage, "force item usage", proto.ItemId,\s*ForceItemUsage.FORCE_USAGE_NONE\)/g,'(proto.forced ? 2 : 0)')
        .replace(/AI_VALUE2_EXISTS\(ForceItemUsage, "force item usage", partner.GetEntry\(\), ForceItemUsage.FORCE_USAGE_NONE\)/g,'(partner.force || 0)')
        .replace(/for \(GuildShareItemEntry const& entry : AI_VALUE\(std::vector<GuildShareItemEntry>, "guild share list"\)\)/g,'for (const entry of bot.shareList)')
        .replace(/AI_VALUE2_EXISTS\(bool, "manual bool", "([^"]+)", false\)/g,'flag("$1")')
        .replace(/SET_AI_VALUE2\(bool, "manual bool", "([^"]+)", (true|false)\)/g,'setFlag("$1", $2)')
        .replace(/RESET_AI_VALUE2\(ItemUsage, "item usage", qualifier.GetQualifier\(\)\);/g,'')
        .replace(/AI_VALUE2\(ItemUsage, "item usage", qualifier.GetQualifier\(\)\)/g,'itemUsage(qualifier, bot)')
        .replace(/#ifdef MANGOSBOT_TWO[\s\S]*?#endif/g,'')
        .replace(/&items/g,'items').replace(/&visitor/g,'visitor').replace(/&localHands/g,'localHands').replace(/ItemUsageValue::/g,'ItemUsageValue.').replace(/UnequipAction::/g,'UnequipAction.').replace(/ChatHelper::/g,'ChatHelper.').replace(/std::to_string/g,'String').replace(/oldMainGuid.IsEmpty\(\)/g,'!oldMainGuid');
}
function production(signature, params, source = usage) {
    let text = adapt(body(source, signature));
    text = text.replace('let dest = 0;', 'let dest = {value:0};').replace(/\(dest & 255\)/g,'(dest.value & 255)');
    try { return new Function(...Object.keys(env), 'return function('+params.join(',')+'){'+text+'}').call(null, ...Object.values(env)); }
    catch (error) { console.error(text); throw error; }
}
let bot;
let guid = 1;
function proto(type, weight, extra={}) {
    const p = {ItemId:guid++, Class:C.ITEM_CLASS_ARMOR, InventoryType:C['INVTYPE_'+type], Quality:2, ItemLevel:10,
        Armor:0, Block:0, Damage:[{DamageMax:0}], Spells:[{SpellId:0}], Flags:0, weight, ...extra};
    if (['WEAPON','2HWEAPON','WEAPONMAINHAND','WEAPONOFFHAND','RANGED','THROWN'].includes(type)) {p.Class=2;p.Damage=[{DamageMax:10}];}
    registry.set(p.ItemId,p); return p;
}
function item(p, bonus=0) {return {proto:p,bonus,guid:guid++,bag:true,broken:false,
    GetProto(){return this.proto;},GetEntry(){return this.proto.ItemId;},IsEquipped(){return !this.bag;},
    GetUInt32Value(f){return f===1?100:this.broken?0:100;},GetObjectGuid(){return this.guid;}};}
function fresh() {
    bot = {worn:new Map(),bags:[],flags:{},combat:false,dead:false,stunned:false,full:false,failOff:false,swaps:0,organic:false,level:30,
        getClass(){return 1;},GetLevel(){return this.level;},GetGuildId(){return this.shareList?.length || 0;},CalculateTalentsPoints(){return 0;},GetFreeTalentPoints(){return 0;},CanDualWield(){return true;},
        CanUseItem(p){return p.unusable?1:0;},GetItemByPos(b,s){return this.worn.get(s)||null;},GetItemByGuid(g){return [...this.worn.values(),...this.bags].find(i=>i.guid===g)||null;},
        CanEquipItem(slot,dest,p,physical,swap,loading,planning){
            assert.equal(loading,true); assert.equal(planning,true);
            const slots=[]; env.FutureSlots(this,p,slots);
            if (!slots.includes(slot)||p.unusable||physical?.foreign) return 1;
            for (const [s,i] of this.worn) if (s!==slot&&i.proto.ItemId===p.ItemId&&(p.Flags&1)) return 1;
            dest.value=slot;return 0;
        },GetGUIDLow(){return 1;},IsInCombat(){return this.combat;},IsAlive(){return !this.dead;},HasUnitState(){return this.stunned;},GetSession(){return {isLogingOut:()=>false};}};
    return bot;
}
const ai = {GetAiObjectContext:()=>({ClearValues(){}}),IsRealPlayer:()=>false,GetMaster:()=>null,
    InventoryIterateItems(v){v.items=[...bot.bags];}};
class FindAllItemVisitor {GetResult(){return this.items;}}
const ItemUsageValue = {InvalidateFutureGearCache(){}};
const flags = {flag:k=>bot.flags[k]||false,setFlag:(k,v)=>{bot.flags[k]=v;}};
let env = {...C, ItemUsage, ForceItemUsage, ItemQualifier, GearEquipPlan, emptyScore, gear_pipeline,ChatHelper:{formatItem:q=>q.GetQualifier()},
    GetBotAI:()=>ai,IsOrganicGearBot:b=>b.organic,MustEquipForQuest:p=>!!p.quest,
    sRandomItemMgr:{GetPlayerSpecId:()=>1, ItemStatWeight(b,q){if(!(q instanceof ItemQualifier))q=new ItemQualifier(q);return q.proto.weight+(q.item?.bonus||0);},ShouldEquipWeaponForSpec:(c,s,p)=>!p.offspec,ShouldEquipArmorForSpec:(c,s,p)=>!p.offspec},
    gear_progress:{LevelingEquipRuleApplies:(o,l)=>o&&l<20,EmptySlotShouldEquip:(s,l,w,r)=>s||(l&&w&&!r)},
    FindAllItemVisitor,ItemUsageValue,UnequipAction:{UnequipItem(a,r,i){bot.worn.delete(15);i.bag=true;bot.bags.push(i);}},...flags,context:ai.GetAiObjectContext(),ai,GetMaster:()=>null,
    sLog:{outError(){throw Error('rollback failed');}},sPlayerbotAIConfig:{logEvent(){}},
    itemUsage:(q,b)=>ItemUsageValue.GetEquipPlan(q,b,q.item).usage};
gear_pipeline.Add = (a,b)=>({weight:a.weight+b.weight,quality:a.quality+b.quality,level:a.level+b.level});
// Compare has no C++ constructs after erasing the parameter types.
gear_pipeline.Compare = new Function('a','b',body(scoreHeader,'inline int Compare'));
env.FutureSlots = production('void FutureSlots(',['bot','proto','slots']);
env.IsHandSlot = production('bool IsHandSlot(',['slot']);
env.BrokenGear = production('bool BrokenGear(',['item']);
env.GearScore = (b,q,s)=>({weight:env.sRandomItemMgr.ItemStatWeight(b,q,s),quality:q.GetProto().Quality,level:q.GetProto().ItemLevel});
env.WornScore = (b,i,s)=>!i||env.BrokenGear(i)?emptyScore():env.GearScore(b,new ItemQualifier(i),s);
env.BetterGearGain = production('bool BetterGearGain(',['a','b']);
ItemUsageValue.GetEquipPlan = production('GearEquipPlan ItemUsageValue::GetEquipPlan(',['qualifier','bot','item','handItems']);
env.GetEquipPlan = ItemUsageValue.GetEquipPlan;
ItemUsageValue.IsProtectedGear = production('bool ItemUsageValue::IsProtectedGear(',['bot','item']);
function wear(slot,i){bot.worn.set(C['EQUIPMENT_SLOT_'+slot],i);i.bag=false;return i;}
function bag(i){bot.bags.push(i);return i;}
function plan(i){return ItemUsageValue.GetEquipPlan(new ItemQualifier(i),bot,i,bot.bags);}
// Native swap fixture: all checks happen before changing either item. It
// deliberately refuses a 2H with an occupied offhand and no storage space.
env.EquipItem = (ai,requester,i,silent,restore,slot)=>{
    if(bot.combat||bot.dead||bot.stunned||i.foreign||i.proto.unusable||(slot===16&&bot.failOff))return false;
    const old=bot.worn.get(slot),off=bot.worn.get(16);
    if(i.proto.InventoryType===C.INVTYPE_2HWEAPON&&off&&bot.full)return false;
    bot.bags=bot.bags.filter(x=>x!==i);if(old){old.bag=true;bot.bags.push(old);}bot.worn.set(slot,i);i.bag=false;bot.swaps++;
    if(i.proto.InventoryType===C.INVTYPE_2HWEAPON&&off){bot.worn.delete(16);off.bag=true;bot.bags.push(off);}return true;
};
let pass = body(equip,'bool EquipUpgradesAction::Execute(');
pass = pass.slice(pass.indexOf('    // GEAR_PIPELINE_W1_20261124: never strip'));
pass = adapt(pass).replace('items.sort([&](Item* a, Item* b) { return weights[a] > weights[b]; });','items.sort((a,b)=>weights.get(b)-weights.get(a));')
    .replace(/weights\[item\] = ([^;]+);/g,'weights.set(item, $1);');
let execute = new Function(...Object.keys(env),'bot',pass).bind(null,...Object.values(env));
// Execute the native CanEquipItem prototype-overload body too. Inventory
// storage, spellbook and session services remain fixtures; the loading,
// planning, challenge, unique and hand-conflict branches are production code.
let native = body(core,'InventoryResult Player::CanEquipItem(uint8 slot, uint16 &dest, ItemPrototype');
for (const name of native.match(/\bEQUIP_ERR_\w+\b/g)) if (!(name in C)) C[name] = next++;
Object.assign(C,{NULL_BAG:255,ITEM_CLASS_QUIVER:11,INVENTORY_SLOT_BAG_START:19,INVENTORY_SLOT_BAG_END:23,PLAYER_MAX_LEVEL:60,
    CHALLENGE_CRAFTMASTER:1,CHALLENGE_VAGRANT_MODE:2,ITEM_QUALITY_NORMAL:1,INVTYPE_2HWEAPON:C.INVTYPE_2HWEAPON,
    ITEM_SUBCLASS_AMMO_POUCH:1,PERM_ENCHANTMENT_SLOT:0,ITEM_FIELD_CREATOR:0});
Object.assign(env,C,{uint32:Number,uint16:Number});
native = native.replace(/DEBUG_LOG\([^\n]+\);/g,'').replace(/MANGOS_ASSERT\([^\n]+\);/g,'').replace(/Item \*(\w+)/g,'Item* $1')
    .replace(/if \(InventoryResult res2 = ([^\n]+)\)\s+return res2;/g,'{ InventoryResult res2 = $1; if (res2) return res2; }');
native = adapt(native).replace(/dest = 0;/g,'dest.value = 0;').replace(/dest = \(\(INVENTORY_SLOT_BAG_0 << 8\) \| eslot\);/g,'dest.value = ((INVENTORY_SLOT_BAG_0 << 8) | eslot);')
    .replace(/if \(let (\w+) =/g,'let $1; if ($1 =')
    .replace(/InventoryResult msg;/g,'let msg;').replace(/ItemPosCountVec off_dest;/g,'let off_dest = [];').replace(/&off_dest/g,'off_dest');
for (const method of ['CanTakeMoreSimilarItems','HasUnitState','IsInCombat','GetSession','HasChallenge','GetLevel','GetObjectGuid','FindEquipSlot','CanUseItem','GetReputationRank','CanEquipUniqueItem','GetItemByPos','CanDualWield','IsTwoHandUsed','CanUnequipItem','CanStoreItem'])
    native = native.replace(new RegExp('(?<![.\\w])'+method+'\\(','g'),'this.'+method+'(');
const nativeEquip = new Function(...Object.keys(env),'return function(slot,dest,pProto,pItem,swap,not_loading,planning){'+native+'}')(...Object.values(env));
const oldFresh = fresh;
fresh = function() {
    const b=oldFresh();
    Object.assign(b,{
        CanEquipItem(slot,dest,p,physical,swap,loading,planning){
            if (arguments.length===4) return nativeEquip.call(this,slot,dest,p.GetProto(),p,physical,true,false);
            return nativeEquip.call(this,slot,dest,p,physical,swap,loading,planning);
        },
        CanTakeMoreSimilarItems(){return 0;},HasChallenge(c){return this.challenge===c;},GetObjectGuid(){return 1;},
        FindEquipSlot(p,slot){const slots=[];env.FutureSlots(this,p,slots);return slot===255?(slots[0]??255):slots.includes(slot)?slot:255;},
        CanUseItem(p,loading){if(p.GetProto){if(loading&&this.dead)return 1;p=p.GetProto();}return p.unusable?1:0;},
        CanEquipUniqueItem(p,except){for(const [s,i] of this.worn)if(s!==except&&i.proto.ItemId===p.ItemId&&(p.Flags&1))return 1;return 0;},
        GetReputationRank(){return this.rep||0;},IsTwoHandUsed(){return this.worn.get(15)?.proto.InventoryType===C.INVTYPE_2HWEAPON;},
        CanUnequipItem(){return this.blockUnequip?1:0;},CanStoreItem(){return this.full?1:0;},
        GetSession(){return {isLogingOut:()=>false,SendNotification:()=>{this.notifications=(this.notifications||0)+1;}};}
    });
    return b;
};
const oldProto=proto;
proto=function(...args){const p=oldProto(...args);p.CanChangeEquipStateInCombat=()=>p.Class===2||p.InventoryType===C.INVTYPE_SHIELD;return p;};
const oldItem=item;
item=function(...args){const i=oldItem(...args);i.HasTemporaryLoot=()=>false;i.IsBindedNotWith=()=>!!i.foreign;i.GetGuidValue=()=>i.creator||0;i.GetEnchantmentId=()=>i.bonus;return i;};
const oldEquip=env.EquipItem;
env.EquipItem=(ai,r,i,silent,restore,slot)=>{
    if(bot.CanEquipItem(slot,{value:0},i.GetProto(),i,true,true,false)!==0)return false;
    return oldEquip(ai,r,i,silent,restore,slot);
};
// Rebind the production pass to the native validation fixture.
const executeNative = new Function(...Object.keys(env),'bot',pass).bind(null,...Object.values(env));
execute = executeNative;
let count=0;function test(name,f){fresh();f();count++;console.log('PASS '+name);}
test('two occupied rings: replace weaker second slot',()=>{wear('FINGER1',item(proto('FINGER',100)));wear('FINGER2',item(proto('FINGER',10)));const i=bag(item(proto('FINGER',50)));assert.equal(plan(i).slot,11);execute(bot);assert.equal(bot.worn.get(11),i);});
test('two occupied trinkets',()=>{wear('TRINKET1',item(proto('TRINKET',100)));wear('TRINKET2',item(proto('TRINKET',10)));assert.equal(plan(bag(item(proto('TRINKET',50)))).slot,13);});
test('dual wield: explicit weaker offhand',()=>{wear('MAINHAND',item(proto('WEAPON',100)));wear('OFFHAND',item(proto('WEAPON',10)));const i=bag(item(proto('WEAPON',50)));assert.equal(plan(i).slot,16);execute(bot);assert.equal(bot.worn.get(16),i);});
test('1H plus shield rejects worse complete 2H set',()=>{wear('MAINHAND',item(proto('WEAPON',40)));wear('OFFHAND',item(proto('SHIELD',35)));assert.equal(plan(bag(item(proto('2HWEAPON',60)))).slot,255);});
test('1H plus shield accepts better 2H',()=>{wear('MAINHAND',item(proto('WEAPON',40)));wear('OFFHAND',item(proto('SHIELD',35)));const i=bag(item(proto('2HWEAPON',90)));execute(bot);assert.equal(bot.worn.get(15),i);assert(!bot.worn.has(16));});
test('2H to 1H plus shield uses pair, including full bags',()=>{bot.full=true;wear('MAINHAND',item(proto('2HWEAPON',100)));const m=bag(item(proto('WEAPON',60))),o=bag(item(proto('SHIELD',60)));assert.equal(plan(m).partner,o);execute(bot);assert.equal(bot.worn.get(15),m);assert.equal(bot.worn.get(16),o);});
test('full bags: failed 2H swap leaves both worn items intact and protected',()=>{bot.full=true;const m=wear('MAINHAND',item(proto('WEAPON',40))),o=wear('OFFHAND',item(proto('SHIELD',35)));const i=bag(item(proto('2HWEAPON',90)));execute(bot);assert.equal(bot.worn.get(15),m);assert.equal(bot.worn.get(16),o);assert.equal(plan(i).usage,1);assert(bot.flags['gear equip pending']);});
test('second equip failure restores original two-hander',()=>{const old=wear('MAINHAND',item(proto('2HWEAPON',100)));bag(item(proto('WEAPON',60)));bag(item(proto('SHIELD',60)));bot.failOff=true;execute(bot);assert.equal(bot.worn.get(15),old);assert(!bot.worn.has(16));});
test('combat defers and protects; retry once cleared',()=>{wear('CHEST',item(proto('CHEST',10)));const i=bag(item(proto('CHEST',50)));bot.combat=true;assert.equal(plan(i).usage,1);execute(bot);assert(i.bag);assert(bot.flags['gear equip retry']);bot.combat=false;execute(bot);assert.equal(bot.worn.get(4),i);});
test('lighter armor with better existing weight',()=>{wear('CHEST',item(proto('CHEST',10,{SubClass:3})));const i=bag(item(proto('CHEST',50,{SubClass:2})));execute(bot);assert.equal(bot.worn.get(4),i);});
test('same template, different random property/enchant contribution',()=>{const p=proto('CHEST',10);wear('CHEST',item(p,2));const i=bag(item(p,40));assert.equal(plan(i).usage,1);execute(bot);assert.equal(bot.worn.get(4),i);});
test('equal physical variants never oscillate',()=>{const p=proto('CHEST',10),old=wear('CHEST',item(p,40));bag(item(p,40));for(let n=0;n<5;n++)execute(bot);assert.equal(bot.worn.get(4),old);assert.equal(bot.swaps,0);});
test('repeated paired passes stop after best set',()=>{wear('MAINHAND',item(proto('2HWEAPON',100)));bag(item(proto('WEAPON',60)));bag(item(proto('SHIELD',60)));execute(bot);const swaps=bot.swaps;for(let n=0;n<10;n++)execute(bot);assert.equal(bot.swaps,swaps);});
test('unusable and foreign physical candidates remain rejected',()=>{assert.equal(plan(bag(item(proto('CHEST',100,{unusable:true})))).slot,255);const i=bag(item(proto('CHEST',100)));i.foreign=true;assert.equal(plan(i).slot,255);});
test('forced worn gear is retained',()=>{const old=wear('CHEST',item(proto('CHEST',10)));old.forced=true;assert.equal(plan(bag(item(proto('CHEST',100)))).slot,255);});
test('organic W2 borrowed armor remains EQUIP below level 20',()=>{bot.organic=true;bot.level=8;const i=bag(item(proto('CHEST',50,{offspec:true})));assert.equal(plan(i).usage,1);});
test('unique-equipped candidates validate each destination',()=>{const p=proto('FINGER',50,{Flags:1});wear('FINGER1',item(p));wear('FINGER2',item(proto('FINGER',10)));assert.equal(plan(bag(item(p,40))).slot,10);});
test('vendor only template list is included in Classic automatic buy',()=>{const s=read(pb+'strategy/actions/BuyAction.cpp');assert(/VendorItemData const\* vItems = pCreature->GetVendorTemplateItems\(\);/.test(s));assert(!/#ifndef MANGOSBOT_ZERO\s+vItems =/.test(s));});
test('native planning preserves runtime and permanent guards',()=>{const s=body(core,'InventoryResult Player::CanEquipItem(uint8 slot, uint16 &dest, ItemPrototype');for(const guard of ['!planning && HasUnitState','!planning && IsInCombat()','!planning && offItem','!planning && IsTwoHandUsed()','CanEquipUniqueItem','CanTakeMoreSimilarItems','CHALLENGE_CRAFTMASTER','CHALLENGE_VAGRANT_MODE','RequiredReputationFaction'])assert(s.includes(guard),guard);assert(read('src/game/Objects/Player.h').includes('bool planning = false'));});
test('all consumers share planner, destructive paths recheck physical items',()=>{assert(body(usage,'ItemUsage ItemUsageValue::QueryItemUsageForEquip(').includes('GetEquipPlan'));for(const p of ['strategy/actions/TalkToQuestGiverAction.cpp','strategy/values/BudgetValues.cpp'])assert(read(pb+p).includes('ItemUsageValue::GetEquipPlan'));for(const p of ['strategy/actions/SellAction.cpp','strategy/actions/DestroyItemAction.cpp','strategy/actions/LootAction.cpp','strategy/actions/CastCustomSpellAction.cpp','strategy/ItemVisitors.h'])assert(read(pb+p).includes('ItemUsageValue::IsProtectedGear'));assert(!pass.includes('oldMainhand'));assert(!pass.includes('mhMaxDmg'));});
test('native loading contract differs from planning and runtime',()=>{wear('MAINHAND',item(proto('WEAPON',40)));wear('OFFHAND',item(proto('SHIELD',30)));const i=bag(item(proto('2HWEAPON',100)));assert.notEqual(bot.CanEquipItem(15,{value:0},i.proto,i,true,false,false),0);assert.equal(bot.CanEquipItem(15,{value:0},i.proto,i,true,true,true),0);assert.equal(bot.CanEquipItem(15,{value:0},i.proto,i,true,true,false),0);bot.full=true;assert.notEqual(bot.CanEquipItem(15,{value:0},i.proto,i,true,true,false),0);assert.equal(bot.CanEquipItem(15,{value:0},i.proto,i,true,true,true),0);});
test('native combat and stun block runtime, not preservation',()=>{const i=bag(item(proto('CHEST',50)));for(const state of ['combat','stunned','dead']){bot[state]=true;assert.equal(plan(i).usage,1);assert.notEqual(bot.CanEquipItem(4,{value:0},i.proto,i,true,true,false),0);bot[state]=false;}});
test('native challenge is permanent and planning sends no notification',()=>{bot.level=10;bot.challenge=C.CHALLENGE_VAGRANT_MODE;const i=bag(item(proto('CHEST',100)));assert.equal(plan(i).slot,255);assert.equal(bot.notifications||0,0);});
test('native required reputation stays a permanent rejection',()=>{const i=bag(item(proto('CHEST',100,{RequiredReputationFaction:1,RequiredReputationRank:3})));assert.equal(plan(i).slot,255);bot.rep=3;assert.equal(plan(i).slot,4);});
test('same destination rules across populations and levels',()=>{for(const organic of [false,true])for(const level of [1,10,20,40,60]){fresh();bot.organic=organic;bot.level=level;wear('FINGER1',item(proto('FINGER',100)));wear('FINGER2',item(proto('FINGER',10)));const i=bag(item(proto('FINGER',50)));execute(bot);assert.equal(bot.worn.get(11),i);}});
test('pair never takes forced bag or guild-share partner',()=>{wear('MAINHAND',item(proto('2HWEAPON',100)));const m=bag(item(proto('WEAPON',60))),o=bag(item(proto('SHIELD',60)));o.force=ForceItemUsage.FORCE_USAGE_BAG;assert.equal(plan(m).slot,255);o.force=0;bot.shareList=[{itemId:o.GetEntry()}];assert.equal(plan(m).slot,255);});
test('explicit forced item may override score but still needs native eligibility',()=>{wear('CHEST',item(proto('CHEST',100)));const i=bag(item(proto('CHEST',10,{forced:true})));assert.equal(plan(i).slot,4);i.foreign=true;assert.equal(plan(i).slot,255);});
test('pending retries are event armed and consumed before action',()=>{const s=read(pb+'strategy/actions/CheckValuesAction.cpp');assert(s.indexOf('"gear equip retry", false);')<s.indexOf('DoSpecificAction("equip upgrades"'));assert(s.includes('!bot->IsInCombat()'));const notify=body(usage,'void ItemUsageValue::GearInventoryChanged(');assert(notify.includes('gear equip pending'));assert(!notify.includes('InventoryIterate'));assert(!pass.includes('ClearExpiredValues'));});
test('best full set chosen before an intermediate two-hander',()=>{wear('MAINHAND',item(proto('2HWEAPON',100)));const intermediate=bag(item(proto('2HWEAPON',110)));const m=bag(item(proto('WEAPON',60))),o=bag(item(proto('SHIELD',60)));execute(bot);assert.equal(bot.worn.get(15),m);assert.equal(bot.worn.get(16),o);assert(intermediate.bag);assert.equal(bot.swaps,2);});
test('both dual-wield upgrades land in a single pass',()=>{wear('MAINHAND',item(proto('WEAPON',10)));wear('OFFHAND',item(proto('WEAPON',5)));const a=bag(item(proto('WEAPON',50))),b=bag(item(proto('WEAPON',40)));execute(bot);assert.equal(bot.worn.get(15),a);assert.equal(bot.worn.get(16),b);const swaps=bot.swaps;execute(bot);assert.equal(bot.swaps,swaps);});
test('failed pair starting with empty hands restores empty mainhand',()=>{bag(item(proto('WEAPON',50)));bag(item(proto('SHIELD',40)));bot.failOff=true;execute(bot);assert(!bot.worn.has(15));assert(!bot.worn.has(16));assert.equal(bot.bags.length,2);});
test('an unchanged broken offhand cannot manufacture upgrade gain',()=>{wear('MAINHAND',item(proto('WEAPON',100)));const broken=wear('OFFHAND',item(proto('WEAPON',200)));broken.broken=true;const worse=bag(item(proto('WEAPONMAINHAND',90)));assert.equal(plan(worse).slot,255);});
test('unseen rewards and acquisitions use same weak ring slot',()=>{wear('FINGER1',item(proto('FINGER',100)));wear('FINGER2',item(proto('FINGER',10)));const p=proto('FINGER',50);assert.equal(ItemUsageValue.GetEquipPlan(new ItemQualifier(p.ItemId),bot,null,null).slot,11);});
test('production removal guard protects deferred physical suffix upgrade',()=>{const p=proto('CHEST',10);wear('CHEST',item(p,2));const upgrade=bag(item(p,40)),junk=bag(item(p,0));bot.combat=true;assert.equal(ItemUsageValue.IsProtectedGear(bot,upgrade),true);assert.equal(ItemUsageValue.IsProtectedGear(bot,junk),false);});
test('template-only vendor runs the production list assembly',()=>{
    const text=read(pb+'strategy/actions/BuyAction.cpp');
    let fragment=text.slice(text.indexOf('            VendorItemData const* tItems'),text.indexOf('            m_items_sorted.erase'));
    fragment=fragment.replace(/\/\/[^\n]*/g,'').replace(/VendorItemData const\* (\w+) =/g,'let $1 =')
        .replace(/VendorItemList m_items_sorted;/,'let m_items_sorted = new VendorList();').replace(/->/g,'.').replace(/continue;/g,'return [];');
    class VendorList extends Array {begin(){return this;}end(){return null;}insert(pos,items){this.unshift(...items);}}
    const p=proto('CHEST',50),entries=new VendorList({item:p.ItemId});
    const get=new Function('pCreature','VendorList',fragment+'return m_items_sorted;');
    const offers=get({GetVendorItems:()=>null,GetVendorTemplateItems:()=>({m_items:entries})},VendorList);
    assert.equal(offers.length,1);assert.equal(offers[0].item,p.ItemId);
    assert.equal(ItemUsageValue.GetEquipPlan(new ItemQualifier(offers[0].item),bot,null,null).usage,1);
});
test('occupied off-spec armor is rejected while organic W2 borrowing is preserved',()=>{wear('CHEST',item(proto('CHEST',10)));const i=bag(item(proto('CHEST',50,{offspec:true})));assert.equal(plan(i).slot,255);bot.organic=true;bot.level=8;assert.equal(plan(i).usage,1);});
test('mandatory quest gear retains its native-eligible override and lock',()=>{wear('CHEST',item(proto('CHEST',100)));const i=bag(item(proto('CHEST',0,{quest:true,offspec:true})));assert.equal(plan(i).usage,1);fresh();wear('CHEST',item(proto('CHEST',0,{quest:true})));assert.equal(plan(bag(item(proto('CHEST',100)))).slot,255);});
console.log('GearPipelineW1Test: '+count+' passed (production planner/pass; mocked native inventory).');
