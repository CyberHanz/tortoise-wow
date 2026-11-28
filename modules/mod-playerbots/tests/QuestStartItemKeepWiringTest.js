// QUEST_START_ITEM_KEEP_20261121: UseQuestGiverItem hands the item to AddQuest
// and does not destroy it itself. The core keeps or removes the start item.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const file = path.join(__dirname, '../src/playerbot/strategy/actions/UseItemAction.cpp');
const text = fs.readFileSync(file, 'utf8');

function body(signature) {
    const start = text.indexOf(signature);
    assert.ok(start !== -1, signature);
    let i = text.indexOf('{', start) + 1;
    let depth = 1;
    while (i < text.length && depth > 0) {
        if (text[i] === '{') depth++;
        else if (text[i] === '}') depth--;
        i++;
    }
    return text.slice(start, i);
}

const fn = body('bool UseAction::UseQuestGiverItem');
const code = fn.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');

assert.match(fn, /QUEST_START_ITEM_KEEP_20261121/);
assert.match(code, /bot->AddQuest\(quest, item\)/);
assert.doesNotMatch(code, /AddQuest\(\s*quest\s*,\s*nullptr\s*\)/);
assert.doesNotMatch(code, /DestroyItemCount/);
assert.doesNotMatch(fn, /\b(1641|1642|1645|1646|1785|1788|6775|6916|7328|7329)\b/);

const accept = code.indexOf('bot->AddQuest(quest, item)');
const complete = code.indexOf('bot->CanCompleteQuest(quest->GetQuestId())');
assert.ok(accept !== -1 && complete > accept, 'completion still happens after the core accept');
assert.ok(code.indexOf('bot->CanAddQuest(quest, true)') !== -1 && code.indexOf('bot->CanAddQuest(quest, true)') < accept);
assert.match(code, /item->GetOwnerGuid\(\) != bot->GetObjectGuid\(\)/);
assert.match(code, /bot->HasItemCount\(proto->ItemId, 1\)/);
assert.match(code, /proto->StartQuest/);

console.log('QuestStartItemKeepWiringTest passed');
