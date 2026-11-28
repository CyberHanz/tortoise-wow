// SPARKWATER_WALK_N3B_20261025: source wiring of the Sparkwater walk fix.
// Run: node tests/SparkwaterWalkN3BWiringTest.js [path/to/sparkwater_walk_node_n3b_20261025.sql]
// Checks: no runtime pathfinding in generateGossipTaxiNodes, endpoint/flight
// diagnostics at load only, organic-only rules intact, no hardcoded ids, and
// (when the SQL path is given) that the SQL is INSERT-only and consistent.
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

const node = pb("TravelNode.cpp"), routes = pb("GossipTaxiRoutes.h"), fb = pb("TravelGraphFallback.h");
const gen = strip(body(node, "uint32 TravelNodeMap::generateGossipTaxiNodes("));
const all = body(node, "void TravelNodeMap::generateAll()");

// No runtime pathfinding / link building any more
expect(gen.length > 0, "generateGossipTaxiNodes found");
expect(!/buildPath\(|getPathFromPath|getPathTo\(|PathFinder|removeLinkTo|setPathTo|setLinkTo/.test(gen), "no pathfinding or link edits in generateGossipTaxiNodes (only generateTaxiPaths makes the flight links)");
expect(!/WALK_LINK_/.test(strip(routes)) && !/WALK_LINK_/.test(strip(node)), "N3 walk-link constants gone");
expect(/generateTaxiPaths\(&paths\)/.test(gen), "flight links still from the restricted native taxi pass");
expect(/getNode\(pos, nullptr, gossip_taxi::NODE_MATCH_RANGE\)/.test(gen), "stored nodes reused within NODE_MATCH_RANGE");
expect(/GossipTaxiNodeSurfaceZ\(pos\)/.test(gen), "runtime fallback node still snapped (N3)");

// Diagnostics
expect(/EndpointWalkProblem\(runtimeNode, nodeOut, nodeIn\)/.test(gen), "endpoint walk access checked");
expect(/FlightLinkProblem\(/.test(gen) && /NO LINK: %s/.test(gen), "flight link failure names its reason");
expect(/Nearest travel node '%s' at %\.1f yd/.test(gen), "endpoint problem names the nearest node");
expect(/getLinks\(\)->find\(endNode\)/.test(gen), "flight link looked up without creating a path entry");
expect(/m_map_nodes\[node->getMapId\(\)\]/.test(gen), "incoming walk links counted over the map");
expect(!/hasToSave/.test(gen), "nothing saved to the DB");

// Startup only: called once in generateAll, before coverage
expect((all.match(/generateGossipTaxiNodes\(\)/g) || []).length === 1 && all.indexOf("generateGossipTaxiNodes()") < all.indexOf("Calculating coverage"), "called once at load, before coverage");
expect((node.match(/generateGossipTaxiNodes\(\)/g) || []).length === 2, "no other caller (definition + generateAll)");

// Organic-only rules intact
expect(/IsOrganicOnlyNodeName\(node->getName\(\)\)/.test(node) && /m_organicOnlyNodes\.insert\(node\)/.test(node), "'(organic walk)' nodes tagged at load");
expect(/OrganicNodeTag\(\)/.test(fb) && /\(organic walk\)/.test(fb), "organic tag is '(organic walk)'");
expect(/isGossipTaxiNode\(node\) \|\| isOrganicOnlyNode\(node\)/.test(node), "getRoute drops gossip/organic nodes as start/end for other units");
expect(node.includes("RouteTaxiFare") && node.includes("GenericBotFixApplies(bot)"), "gossip cost uses shared native eligibility");

// No ids in the new code
const n3b = strip(routes.slice(routes.indexOf("SPARKWATER_WALK_N3B_20261025"))) + gen;
expect(!/\b(117|116|311|322|486|1207|1833|1865|5536|50597|50598)\b/.test(n3b), "no hardcoded node/taxi/npc/zone ids in the new code");
expect(!/TeleportTo|NearTeleport/.test(n3b), "no teleports");

// Optional: the SQL hand-in
const sqlPath = process.argv[2];
if (sqlPath) {
    const sql = fs.readFileSync(sqlPath, "utf8");
    const code = sql.split("\n").filter((l) => !l.startsWith("--")).join("\n");
    expect(!/\b(UPDATE|DELETE|REPLACE|DROP|TRUNCATE|ALTER)\b/i.test(code), "SQL is INSERT-only");
    const nodeRow = /\((\d+),'([^']*)',1,([-\d.]+),([-\d.]+),([-\d.]+),1\)/.exec(code);
    expect(nodeRow && nodeRow[2].endsWith("(organic walk)"), "new node carries the organic tag");
    const id = nodeRow ? +nodeRow[1] : -1;
    const links = [...code.matchAll(/\((\d+),(\d+),1,0,([\d.]+),([\d.]+),0,1,(\d+),(\d+),(\d+)\)/g)];
    expect(links.length === 2 && links.some((l) => +l[1] === id) && links.some((l) => +l[2] === id), "two walk links, one out of and one into the new node");
    let ok = true;
    for (const l of links) {
        const pts = [...code.matchAll(new RegExp(`\\(${l[1]},${l[2]},(\\d+),1,([-\\d.]+),([-\\d.]+),([-\\d.]+)\\)`, "g"))];
        const nr = pts.map((p) => +p[1]);
        if (pts.length < 2 || nr.some((n, i) => n !== i)) ok = false;
        let len = 0;
        for (let i = 1; i < pts.length; i++) len += Math.hypot(pts[i][2] - pts[i - 1][2], pts[i][3] - pts[i - 1][3], pts[i][4] - pts[i - 1][4]);
        if (Math.abs(len - +l[3]) > 0.5) ok = false;
        if (pts.some((p, i) => i && Math.hypot(p[2] - pts[i - 1][2], p[3] - pts[i - 1][3]) > 8.5)) ok = false;
    }
    expect(ok, "stored paths: consecutive nr, length = link distance, steps <= 8 yd");
    if (nodeRow) {
        const dz = 19.91 - +nodeRow[5];
        expect(Math.hypot(+nodeRow[3] - 818.91, +nodeRow[4] + 5006.31, dz) < 15, "new node within NODE_MATCH_RANGE of its taxi node (test data)");
    }
    expect(/START TRANSACTION;/.test(code) && /COMMIT;/.test(code), "SQL in one transaction");
}

console.log(failed ? `${failed} failures` : "all passed");
process.exit(failed ? 1 : 0);
