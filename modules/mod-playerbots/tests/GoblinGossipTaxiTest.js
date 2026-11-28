// GOBLIN_GOSSIP_TAXI_20261022: static wiring checks (node, no build).
// Run from modules/mod-playerbots/tests: node GoblinGossipTaxiTest.js
'use strict';
const fs = require('fs');
const path = require('path');

const src = path.join(__dirname, '..', 'src', 'playerbot');
const read = (p) => fs.readFileSync(path.join(src, p), 'utf8');

const routes = read('GossipTaxiRoutes.h');
const nodeCpp = read('TravelNode.cpp');
const nodeH = read('TravelNode.h');
const move = read(path.join('strategy', 'actions', 'MovementActions.cpp'));

let failed = 0;
function check(name, ok) {
    console.log((ok ? 'PASS ' : 'FAIL ') + name);
    if (!ok) failed++;
}
function body(text, signature) {
    const start = text.indexOf(signature);
    if (start < 0) return '';
    let i = text.indexOf('{', start), depth = 0;
    for (let j = i; j < text.length; j++) {
        if (text[j] === '{') depth++;
        else if (text[j] === '}' && --depth === 0) return text.slice(i, j + 1);
    }
    return '';
}

// Data
check('route 311 -> npc 50597', /\{ 311, 50597,/.test(routes));
check('route 322 -> npc 50598', /\{ 322, 50598,/.test(routes));
check('taxi icon is GOSSIP_ICON_TAXI (2)', /TAXI_ICON = 2;/.test(routes));

// Graph
const gen = body(nodeCpp, 'uint32 TravelNodeMap::generateGossipTaxiNodes()');
check('nodes created at the taxi node positions', /taxiNode->map_id, taxiNode->x, taxiNode->y, taxiNode->z/.test(gen));
check('existing nodes are reused', /getNode\(pos, nullptr, gossip_taxi::NODE_MATCH_RANGE\)/.test(gen));
check('links built by the native taxi pass, restricted', /generateTaxiPaths\(&paths\)/.test(gen));
check('generateGossipTaxiNodes does not mark the store for saving', !/hasToSave/.test(gen));
const all = body(nodeCpp, 'void TravelNodeMap::generateAll()');
check('called after generation, before coverage', all.indexOf('generateGossipTaxiNodes()') > 0 &&
    all.indexOf('generateGossipTaxiNodes()') < all.indexOf('Calculating coverage') &&
    all.lastIndexOf('generateTaxiPaths()') < all.indexOf('generateGossipTaxiNodes()'));
const taxi = body(nodeCpp, 'void TravelNodeMap::generateTaxiPaths(');
check('taxi pass filter only when given', /if \(onlyPaths && !onlyPaths->count\(taxiPath->ID\)\)/.test(taxi));
check('header default keeps old calls', /void generateTaxiPaths\(std::set<uint32> const\* onlyPaths = nullptr\);/.test(nodeH));

// Cost: organic only, only the known-node rule is lifted
const cost = body(nodeCpp, 'float TravelNodePath::getCost(');
check("cost: synthetic bots share native fare check", cost.includes("GenericBotFixApplies(bot)") && cost.includes("fare > cGold"));
check('cost: price check unchanged', /taxiPath->price > cGold/.test(cost));
check("cost: ordinary flights need both endpoints", nodeCpp.includes("KnowsTaxiNode(known, path->from)") && nodeCpp.includes("KnowsTaxiNode(known, path->to)"));

// Route: nodes hidden from non-organic units
const route = body(nodeCpp, 'TravelNodeRoute TravelNodeMap::getRoute(WorldPosition startPos');
check("route: private endpoints available to synthetic bots", route.includes("!ai::GenericBotFixApplies(player)") && route.includes("isGossipTaxiNode(node) || isOrganicOnlyNode(node)"));
check('removeNode forgets the node', /m_gossipTaxiNodes\.erase\(node\)/.test(body(nodeCpp, 'void TravelNodeMap::removeNode(')));

// Movement: real gossip, organic only, no teleport / no credit
const useTaxi = body(move, 'bool MovementAction::UseTaxi(');
check("UseTaxi: native gossip for all synthetic bots", useTaxi.includes("GenericBotFixApplies(bot) && UseGossipTaxi(ai, *gossipRoute)"));
const gossip = body(move, 'bool UseGossipTaxi(PlayerbotAI* ai, gossip_taxi::Route const& route)');
check('gossip: interaction check before talking', gossip.indexOf('GetNPCIfCanInteractWith') > 0 && gossip.indexOf('GetNPCIfCanInteractWith') < gossip.indexOf('HandleGossipHelloOpcode'));
check('gossip: core hello handler', /HandleGossipHelloOpcode\(hello\)/.test(gossip));
check('gossip: picks the option with the taxi icon', /m_gIcon == gossip_taxi::TAXI_ICON/.test(gossip));
check('gossip: core select handler', /HandleGossipSelectOptionOpcode\(select\)/.test(gossip));
check('gossip: no teleport, no taxi call, no quest credit', !/TeleportTo|ActivateTaxiPathTo|SetTaximaskNode|KilledMonster|CompleteQuest|RewardQuest|AreaExploredOrEventHappens/.test(gossip));
check('gossip: diagnostics line', /\[GossipTaxi\] event=%s/.test(move));

console.log(failed ? failed + ' failed' : 'all passed');
process.exitCode = failed ? 1 : 0;
