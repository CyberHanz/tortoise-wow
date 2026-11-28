// Source wiring test for INV_SAVE_DUPKEY_20261026 (layer-aware for UAF_MOVEITEM_RETURN_20261026).
// Run (module root): node tests/InvSaveDupkeyWiringTest.js
// Checks that GiveItemAction / GuildShareItemAction hand an already-persisted item to the
// receiver with MoveItemToInventory(dest, item, true, true) (core Trade pattern), that the
// marker is present, and that nothing else in either file changed.
// Exactly two states are accepted per file:
//   1. dupkey-post                (INV_SAVE_DUPKEY_20261026 only)
//   2. dupkey-post + UAF layer    (plus the exact UAF_MOVEITEM_RETURN_20261026 lines of UAF.patch)
// The known UAF lines are normalized back to dupkey-post and the result must match the
// dupkey-post sha256; with the marked INV line reverted it must match the pre-fix sha256.
// Any other change fails. The state machine itself is covered by tests/InvSaveDupkeyTest.cpp.
const fs = require("fs");
const path = require("path");
const crypto = require("crypto");

const root = path.resolve(__dirname, "..");
const MARKER = "INV_SAVE_DUPKEY_20261026";
const UAF = "UAF_MOVEITEM_RETURN_20261026";
const OLD = "            receiver->MoveItemToInventory(dest, item, true);";
const NEW_CALL = "receiver->MoveItemToInventory(dest, item, true, true);";
const INV_LINE = "            receiver->MoveItemToInventory(dest, item, true, true); // INV_SAVE_DUPKEY_20261026: item already in character_inventory -> CHANGED (UPDATE), not NEW (INSERT); same as core Trade";
const MOVE_FROM = "            bot->MoveItemFromInventory(item->GetBagSlot(), item->GetSlot(), true);";
const UAF_PROTO = "            ItemPrototype const* givenProto = item->GetProto(); // UAF_MOVEITEM_RETURN_20261026: read before the move, a stack merge may delete item";
const UAF_STORED = "            Item* stored = // UAF_MOVEITEM_RETURN_20261026: returned stack (item itself or merge target); item may be deleted";

let failed = 0;
function expect(condition, name) {
    console.log((condition ? "PASS " : "FAIL ") + name);
    if (!condition) failed++;
}
const sha = (s) => crypto.createHash("sha256").update(s, "utf8").digest("hex");
const count = (s, sub) => s.split(sub).length - 1;
const countLines = (ls, l) => ls.filter((x) => x === l).length;

const files = [
    { rel: "src/playerbot/strategy/actions/GiveItemAction.cpp",
      pre: "be875092f1b5636e556565924c34eb66cfc3789ebbea2bc3eba67c729997307a",
      post: "c271940e625245e2b5c68d6e4fa94d3a2d9405ab6d0ad782ae5d812e81ab20bf",
      owner: "            item->SetOwnerGuid(target->GetObjectGuid());",
      uafAdd: [UAF_PROTO,
               "            uint32 givenCount = item->GetCount();               // UAF_MOVEITEM_RETURN_20261026",
               UAF_STORED],
      uafMsg: "            out << \"Got \" << (stored ? chat->formatItem(stored, givenCount) : chat->formatItem(givenProto, givenCount)) << \" from \" << bot->GetName(); // UAF_MOVEITEM_RETURN_20261026",
      postMsg: "            out << \"Got \" << chat->formatItem(item, item->GetCount()) << \" from \" << bot->GetName();",
      uafMarkers: 4 },
    { rel: "src/playerbot/strategy/actions/GuildShareItemAction.cpp",
      pre: "58432926430e77062a5bc6bd977fa0318b23bee7da98d646de134508da4dec6c",
      post: "0f07fd9170a9b7f17ea2ce7a107d3bfe043f1891d4bad82566d44e3401cc221d",
      owner: "            item->SetOwnerGuid(receiver->GetObjectGuid());",
      uafAdd: [UAF_PROTO, UAF_STORED],
      uafMsg: "            receiverOut << \"Got \" << (stored ? chat->formatItem(stored, giveCount) : chat->formatItem(givenProto, giveCount)) << \" from guild member \" << bot->GetName(); // UAF_MOVEITEM_RETURN_20261026",
      postMsg: "            receiverOut << \"Got \" << chat->formatItem(item, giveCount) << \" from guild member \" << bot->GetName();",
      uafMarkers: 3 },
];

for (const f of files) {
    const n = path.basename(f.rel);
    const text = fs.readFileSync(path.join(root, f.rel), "utf8");
    const lines = text.split("\n");
    const layered = text.includes(UAF);
    console.log(`INFO ${n}: state = ${layered ? "dupkey+UAF" : "dupkey-only"}`);
    expect(!text.includes("\r"), `${n}: LF line endings`);
    // --- Hard dupkey guard (both states) ---
    expect(count(text, MARKER) === 1, `${n}: marker ${MARKER} exactly once`);
    expect(countLines(lines, INV_LINE) === 1, `${n}: INV_SAVE_DUPKEY line byte-identical, exactly once`);
    expect(count(text, NEW_CALL) === 1, `${n}: one 4-arg MoveItemToInventory(dest, item, true, true)`);
    expect(!/MoveItemToInventory\(\s*dest\s*,\s*item\s*,\s*true\s*\)/.test(text), `${n}: no 3-arg MoveItemToInventory(dest, item, true) left`);
    expect(count(text, "MoveItemToInventory(") === 1, `${n}: exactly one MoveItemToInventory call site`);
    const calls = [...text.matchAll(/MoveItemToInventory\s*\(([^;]*?)\)\s*;/g)];
    expect(calls.length >= 1 && calls.every((m) => { const a = m[1].split(",").map((s) => s.trim()); return a.length === 4 && a[3] === "true"; }),
        `${n}: every MoveItemToInventory call has 4 args with in_characterInventoryDB = true`);
    const idx = lines.findIndex((l) => l === INV_LINE);
    // Trade-order preconditions just before the call: remove from giver, set new owner (UAF: then 'Item* stored =').
    const seq = layered ? [MOVE_FROM, f.owner, UAF_STORED] : [MOVE_FROM, f.owner];
    expect(idx >= seq.length && seq.every((l, i) => lines[idx - seq.length + i] === l),
        `${n}: MoveItemFromInventory(.., true) -> SetOwnerGuid(receiver)${layered ? " -> Item* stored =" : ""} -> move, in order`);
    // --- UAF layer: only the exact known lines ---
    if (layered) {
        expect(count(text, UAF) === f.uafMarkers, `${n}: ${UAF} exactly ${f.uafMarkers}x (no unknown UAF-marked lines)`);
        expect(f.uafAdd.every((l) => countLines(lines, l) === 1), `${n}: each known UAF line present exactly once`);
        expect(countLines(lines, f.uafMsg) === 1 && countLines(lines, f.postMsg) === 0, `${n}: message uses returned 'stored' (UAF line exact)`);
        expect(lines.findIndex((l) => l === UAF_PROTO) < lines.findIndex((l) => l === MOVE_FROM), `${n}: givenProto read before MoveItemFromInventory`);
        // 'item' must not be used after the move within the enclosing block.
        let depth = 0, used = [];
        for (let i = idx + 1; i < lines.length; i++) {
            const code = lines[i].replace(/\/\/.*$/, "");
            depth += count(code, "{") - count(code, "}");
            if (depth < 0) break;
            if (/\bitem\b/.test(code)) used.push(i + 1);
        }
        expect(used.length === 0, `${n}: no use of 'item' after the move in its block${used.length ? " (lines " + used.join(",") + ")" : ""}`);
    }
    // --- Rest of file unchanged: normalize known UAF lines back to dupkey-post ---
    const norm = lines.filter((l) => !f.uafAdd.includes(l)).map((l) => (l === f.uafMsg ? f.postMsg : l));
    expect(sha(norm.join("\n")) === f.post, `${n}: ${layered ? "UAF-normalized file" : "file"} identical to dupkey-post (sha256)`);
    expect(lines.length === norm.length + (layered ? f.uafAdd.length : 0), `${n}: line count = dupkey-post${layered ? " + " + f.uafAdd.length + " UAF lines" : ""}`);
    const nIdx = norm.findIndex((l) => l === INV_LINE);
    const reverted = norm.slice(); if (nIdx >= 0) reverted[nIdx] = OLD;
    expect(sha(reverted.join("\n")) === f.pre, `${n}: with INV line reverted identical to pre-fix (sha256)`);
}

// Untouched split path in GuildShare still creates a brand-new item (correct NEW insert).
const gs = fs.readFileSync(path.join(root, files[1].rel), "utf8");
expect(gs.includes("Item* newItem = Item::CreateItem(itemId, giveCount, receiver);") && gs.includes("receiver->StoreItem(dest, newItem, true);"),
    "GuildShareItemAction: partial-stack path still uses CreateItem+StoreItem (fresh NEW item)");

// Optional core checks when run inside the full tree (modules/mod-playerbots -> ../../src).
const core = path.resolve(root, "..", "..", "src", "game");
const playerH = path.join(core, "Objects", "Player.h");
const trade = path.join(core, "Handlers", "TradeHandler.cpp");
if (fs.existsSync(playerH) && fs.existsSync(trade)) {
    const h = fs.readFileSync(playerH, "utf8");
    expect(h.includes("Item* MoveItemToInventory(ItemPosCountVec const& dest, Item* pItem, bool update, bool in_characterInventoryDB = false);"),
        "core: Player.h MoveItemToInventory signature (4th arg in_characterInventoryDB)");
    const t = fs.readFileSync(trade, "utf8");
    expect(t.includes("trader->MoveItemToInventory(traderDst, myItems[i], true, true);"), "core: Trade uses (.., true, true)");
} else {
    console.log("SKIP core signature checks (core tree not present)");
}

console.log(failed ? `FAILED (${failed})` : "ALL OK");
process.exit(failed ? 1 : 0);
