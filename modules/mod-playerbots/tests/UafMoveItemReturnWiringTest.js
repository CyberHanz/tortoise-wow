// Source wiring test for UAF_MOVEITEM_RETURN_20261026 (on top of INV_SAVE_DUPKEY_20261026).
// Run (module root): node tests/UafMoveItemReturnWiringTest.js
// Checks: after MoveItemToInventory the code no longer touches `item`, the returned pointer
// `stored` is used (null-checked), values are read before the move, the INV_SAVE_DUPKEY line is
// byte-identical, and nothing else changed (reverting the UAF lines gives the exact
// INV_SAVE_DUPKEY post-fix file, sha256). State machine: tests/UafMoveItemReturnTest.cpp.
const fs = require("fs");
const path = require("path");
const crypto = require("crypto");

const root = path.resolve(__dirname, "..");
const UAF = "UAF_MOVEITEM_RETURN_20261026";
const INV_LINE = "            receiver->MoveItemToInventory(dest, item, true, true); // INV_SAVE_DUPKEY_20261026: item already in character_inventory -> CHANGED (UPDATE), not NEW (INSERT); same as core Trade";
const STORED = "            Item* stored = // UAF_MOVEITEM_RETURN_20261026: returned stack (item itself or merge target); item may be deleted";
const PROTO = "            ItemPrototype const* givenProto = item->GetProto(); // UAF_MOVEITEM_RETURN_20261026: read before the move, a stack merge may delete item";

let failed = 0;
function expect(c, name) { console.log((c ? "PASS " : "FAIL ") + name); if (!c) failed++; }
const sha = (s) => crypto.createHash("sha256").update(s, "utf8").digest("hex");
const count = (s, sub) => s.split(sub).length - 1;

const files = [
    { rel: "src/playerbot/strategy/actions/GiveItemAction.cpp",
      dupkeySha: "c271940e625245e2b5c68d6e4fa94d3a2d9405ab6d0ad782ae5d812e81ab20bf",
      extraPre: ["            uint32 givenCount = item->GetCount();               // UAF_MOVEITEM_RETURN_20261026"],
      newMsg: '            out << "Got " << (stored ? chat->formatItem(stored, givenCount) : chat->formatItem(givenProto, givenCount)) << " from " << bot->GetName(); // UAF_MOVEITEM_RETURN_20261026',
      oldMsg: '            out << "Got " << chat->formatItem(item, item->GetCount()) << " from " << bot->GetName();',
      markers: 4 },
    { rel: "src/playerbot/strategy/actions/GuildShareItemAction.cpp",
      dupkeySha: "0f07fd9170a9b7f17ea2ce7a107d3bfe043f1891d4bad82566d44e3401cc221d",
      extraPre: [],
      newMsg: '            receiverOut << "Got " << (stored ? chat->formatItem(stored, giveCount) : chat->formatItem(givenProto, giveCount)) << " from guild member " << bot->GetName(); // UAF_MOVEITEM_RETURN_20261026',
      oldMsg: '            receiverOut << "Got " << chat->formatItem(item, giveCount) << " from guild member " << bot->GetName();',
      markers: 3 },
];

for (const f of files) {
    const n = path.basename(f.rel);
    const text = fs.readFileSync(path.join(root, f.rel), "utf8");
    const lines = text.split("\n");
    expect(!text.includes("\r"), `${n}: LF line endings`);
    expect(count(text, INV_LINE) === 1, `${n}: INV_SAVE_DUPKEY_20261026 line byte-identical, once`);
    expect(count(text, "INV_SAVE_DUPKEY_20261026") === 1, `${n}: INV_SAVE_DUPKEY marker once`);
    expect(count(text, UAF) === f.markers, `${n}: ${UAF} marker on ${f.markers} lines`);
    const inv = lines.indexOf(INV_LINE);
    expect(inv > 0 && lines[inv - 1] === STORED, `${n}: return value captured: 'Item* stored =' directly before the move`);
    const proto = lines.indexOf(PROTO);
    const from = lines.findIndex((l) => l.includes("bot->MoveItemFromInventory("));
    expect(proto >= 0 && proto < from, `${n}: prototype read before MoveItemFromInventory`);
    for (const e of f.extraPre) expect(lines.indexOf(e) >= 0 && lines.indexOf(e) < from, `${n}: count read before the move`);
    expect(lines.indexOf(f.newMsg) > inv, `${n}: message uses returned 'stored' with null-check`);
    expect(!text.includes(f.oldMsg), `${n}: old message (deref of item after move) removed`);
    // After the move, within this block, `item` must not be dereferenced any more.
    let end = inv + 1, depth = 0;
    for (; end < lines.length; end++) { depth += count(lines[end], "{") - count(lines[end], "}"); if (depth < 0) break; }
    const after = lines.slice(inv + 1, end).join("\n");
    expect(!/\bitem\s*->/.test(after) && !/formatItem\(\s*item\s*,/.test(after), `${n}: no use of 'item' after MoveItemToInventory in the block`);
    // Revert the UAF lines -> must equal the INV_SAVE_DUPKEY post-fix file exactly.
    const rev = lines.filter((l) => !(l === PROTO || l === STORED || f.extraPre.includes(l))).map((l) => (l === f.newMsg ? f.oldMsg : l));
    expect(sha(rev.join("\n")) === f.dupkeySha, `${n}: rest of file identical to INV_SAVE_DUPKEY post (sha256)`);
    expect(lines.length === rev.length + 2 + f.extraPre.length, `${n}: only ${2 + f.extraPre.length} lines added, 1 replaced`);
}

console.log(failed ? `FAILED (${failed})` : "ALL OK");
process.exit(failed ? 1 : 0);
