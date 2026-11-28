#!/usr/bin/env python3
"""Native map admission, reaction timers, queue selection and PREPARE gates.

Deterministic services; no realm, database, terrain or gameplay validation.
Use --map-source to reproduce the failure against a saved pre-fix Map.cpp.
"""
import argparse
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]
PB = ROOT / 'modules/mod-playerbots/src/playerbot'


def body(text, signature):
    start = text.index(signature)
    brace = text.index('{', start)
    end, depth = brace + 1, 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--map-source', type=Path, default=ROOT / 'src/game/Maps/Map.cpp')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    source = args.map_source.read_text()
    admitted = body(source, 'else if (Script_IsAIUpdateDue(player, elapsed))')[5:]
    # The following else branch is also production: not-due work advances its
    # delay in the hook and consumes the clock without entering the AI queue.
    start = source.index('else if (Script_IsAIUpdateDue(player, elapsed))')
    tail = source[start + len(body(source, 'else if (Script_IsAIUpdateDue(player, elapsed))')):]
    not_due = body(tail, 'else')
    advance = body((PB / 'PlayerbotAIBase.cpp').read_text(),
                   'void PlayerbotAIBase::AdvanceMinimalUpdateDelay(')
    due = body((PB / 'PlayerbotScripts.cpp').read_text(), 'bool IsAIUpdateDue(').replace(' override', '')
    clock = body((ROOT / 'src/game/Objects/Player.h').read_text(), 'uint32 GetAIElapsed(')
    clock += '\n' + body((ROOT / 'src/game/Objects/Player.h').read_text(), 'uint32 ConsumeAIElapsed(')
    reactions = (PB / 'strategy/ReactionEngine.cpp').read_text()
    reaction_update = body(reactions, 'bool Reaction::Update(')
    engine_update = body(reactions, 'bool ReactionEngine::Update(')
    chooser = body((PB / 'strategy/actions/ChooseTravelTargetAction.cpp').read_text(),
                   'bool ChooseTravelTargetAction::isUseful()')
    pending = body((PB / 'strategy/values/TravelValues.h').read_text(), 'inline bool IsTravelSearchPending(')
    queue = (PB / 'strategy/Queue.cpp').read_text()
    queue_select = body(queue, 'ActionBasket* Queue::Peek()')
    queue_select += '\n' + body(queue, 'ActionNode* Queue::Pop(')
    fixture = r'''
#include <algorithm>
#include <cstdint>
#include <future>
#include <iostream>
#include <list>
#include <stdexcept>
#include <string>
#include <vector>
using uint32 = uint32_t;
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
struct { bool enabled = true; uint32 reactDelay = 300; } sPlayerbotAIConfig;
struct PlayerbotAIBase {
    uint32 aiInternalUpdateDelay = 0;
    void AdvanceMinimalUpdateDelay(uint32);
    uint32 GetAIInternalUpdateDelay() const { return aiInternalUpdateDelay; }
};
@ADVANCE@
struct PlayerbotAI : PlayerbotAIBase {
    bool transition = false, wake = false, travel = true;
    bool HasPendingTransition() const { return transition; }
    bool AllowActivity(int) const { return travel; }
};
struct Player {
    uint32 m_lastAIUpdateMs = 1000;
    PlayerbotAI* ai;
    bool sickness = false;
    @CLOCK@
    uint32 BackgroundAIDueAge(uint32) const { return 0; }
};
PlayerbotAI* GetBotAI(Player* p) { return p->ai; }
struct PlayerbotInteractionWake {
    static bool ShouldForceUpdate(Player*, PlayerbotAI* ai) { return ai->wake; }
};
struct Script { @DUE@ } script;
bool Script_IsAIUpdateDue(Player* p, uint32 diff) { return script.IsAIUpdateDue(p, diff); }
struct Request { uint32 elapsed, dueAge = 0; };
std::vector<Request> background;
bool Admit(Player* player, uint32 now, bool budget = true, bool valid = true,
           bool immediate = false, uint32 cap = 250) {
    uint32 elapsed = std::min(cap, player->GetAIElapsed(now));
    Request request{elapsed};
    background.clear();
    if (immediate) background.push_back(request);
    else @ADMITTED@
    @NOT_DUE@
    if (background.empty() || !budget || !valid) return false;
    player->ConsumeAIElapsed(now);
    player->ai->AdvanceMinimalUpdateDelay(background[0].elapsed);
    return true;
}
struct Reaction {
    bool valid = false;
    uint32 duration = 0;
    bool IsActive() const { return valid && duration > 100U; }
    bool Update(uint32 elapsed);
};
@REACTION_UPDATE@
struct ReactionEngine {
    uint32 aiReactionUpdateDelay = 0;
    Reaction ongoingReaction;
    bool incoming = false;
    bool IsReacting() const { return ongoingReaction.valid; }
    bool HasIncomingReaction() const { return incoming; }
    bool CanUpdateAIReaction() const { return aiReactionUpdateDelay < 100U; }
    void StopReaction() { ongoingReaction = {}; aiReactionUpdateDelay = 0; }
    void StartReaction() { ongoingReaction = {true, 300}; incoming = false; }
    bool FindReaction(bool) { return false; }
    bool Update(uint32, bool, bool, bool&);
};
@ENGINE_UPDATE@
struct ActionNode { std::string name; };
struct ActionBasket {
    ActionNode* node; float relevance;
    float getRelevance() const { return relevance; }
    ActionNode* getAction() { return node; }
};
struct Queue {
    std::list<ActionBasket*> actions;
    ActionBasket* Peek();
    ActionNode* Pop(ActionBasket* action = nullptr);
};
@QUEUE_SELECT@
enum { TRAVEL_ACTIVITY };
bool ResurrectionSicknessBlocksActivity(Player* p) { return p->sickness; }
struct ChooseTravelTargetAction {
    Player* bot; PlayerbotAI* ai;
    bool movable = true, active = false;
    bool Value(std::string const& name) { return name == "can move around" ? movable : active; }
    bool isUseful();
};
#define AI_VALUE(type, name) Value(name)
@CHOOSER@
#undef AI_VALUE
using FutureDestinations = std::future<std::vector<int>>;
@PENDING@
int main() {
    PlayerbotAI ai; Player p{1000, &ai};
    // Native due hook preserves capped advancement while waiting. Deferral
    // and stale ownership preserve the unconsumed clock, including wrap.
    ai.aiInternalUpdateDelay = 1000;
    CHECK(!Admit(&p, 6000));
    CHECK(ai.aiInternalUpdateDelay == 750 && p.m_lastAIUpdateMs == 6000);
    ai.aiInternalUpdateDelay = 0;
    CHECK(!Admit(&p, 7000, false)); CHECK(p.m_lastAIUpdateMs == 6000);
    CHECK(!Admit(&p, 8000, true, false)); CHECK(p.m_lastAIUpdateMs == 6000);
    CHECK(Admit(&p, 9000)); uint32 const deferredElapsed = background[0].elapsed;
    CHECK(p.GetAIElapsed(9000) == 0);
    p.m_lastAIUpdateMs = 0xfffffff0U;
    CHECK(Admit(&p, 0x100U)); uint32 const wrappedElapsed = background[0].elapsed;
    // Foreground/player-led and instance dispatch keeps its existing cap.
    p.m_lastAIUpdateMs = 1000;
    CHECK(Admit(&p, 61000, true, true, true, 500));
    CHECK(background[0].elapsed == 500);
    sPlayerbotAIConfig.enabled = false;
    CHECK(!Admit(&p, 62000)); CHECK(p.m_lastAIUpdateMs == 62000);
    sPlayerbotAIConfig.enabled = true;

    // A ready PREPARE future waits behind a native reaction. At a 60s map
    // queue round, the old 250ms delivery stretched a 1s reaction to 240s.
    p.m_lastAIUpdateMs = 1000; ai.aiInternalUpdateDelay = 0;
    ReactionEngine engine; engine.ongoingReaction = {true, 1000};
    std::promise<std::vector<int>> promise;
    FutureDestinations result = promise.get_future();
    CHECK(IsTravelSearchPending(result));
    promise.set_value({17}); CHECK(!IsTravelSearchPending(result));
    CHECK(Admit(&p, 61000));
    bool found = false;
    std::cout << "AI elapsed delivered after 60s: " << background[0].elapsed << "ms" << std::endl;
    bool blocked = engine.Update(background[0].elapsed, false, false, found);
    unsigned rounds = 1;
    while (blocked && rounds < 8) {
        ++rounds;
        CHECK(Admit(&p, 1000 + rounds * 60000));
        blocked = engine.Update(background[0].elapsed, false, false, found);
    }
    std::cout << "Queue rounds before ordinary selection: " << rounds << std::endl;
    CHECK(rounds == 1 && !blocked);
    CHECK(!engine.IsReacting() && !found);
    CHECK(deferredElapsed == 3000 && wrappedElapsed == 272);
    ChooseTravelTargetAction chooser{&p, &ai};
    CHECK(chooser.isUseful());
    Queue queue;
    ActionNode choose{"choose travel target"}, check{"check values"}, loot{"loot"};
    queue.actions.push_back(new ActionBasket{&check, 1.0f});
    queue.actions.push_back(new ActionBasket{&choose, 6.98f});
    CHECK(queue.Peek()->getAction() == &choose); CHECK(queue.Pop() == &choose);
    CHECK(result.get() == std::vector<int>{17}); CHECK(!result.valid());
    CHECK(!IsTravelSearchPending(result));
    queue.actions.push_back(new ActionBasket{&choose, 6.98f});
    queue.actions.push_back(new ActionBasket{&loot, 100.0f});
    CHECK(queue.Pop() == &loot); CHECK(queue.Pop() == &choose); CHECK(queue.Pop() == &check);
    // No new bypass of live travel gates or pending/incoming reactions.
    p.sickness = true; CHECK(!chooser.isUseful()); p.sickness = false;
    ai.travel = false; CHECK(!chooser.isUseful()); ai.travel = true;
    chooser.movable = false; CHECK(!chooser.isUseful()); chooser.movable = true;
    chooser.active = true; CHECK(!chooser.isUseful());
    engine.incoming = true;
    CHECK(engine.Update(60000, false, false, found));
    CHECK(engine.IsReacting());
    CHECK(engine.Update(100, false, false, found));
    CHECK(!engine.Update(200, false, false, found));
    std::cout << "PREPARE scheduling: native admission/reaction/queue/gates passed\n";
}
'''
    for key, value in {'ADVANCE': advance, 'CLOCK': clock, 'DUE': due,
                       'ADMITTED': admitted, 'NOT_DUE': not_due,
                       'REACTION_UPDATE': reaction_update, 'ENGINE_UPDATE': engine_update,
                       'QUEUE_SELECT': queue_select, 'CHOOSER': chooser, 'PENDING': pending}.items():
        fixture = fixture.replace('@' + key + '@', value)
    cpp = args.out / 'TravelPrepareSchedulingTest.cpp'
    exe = args.out / 'TravelPrepareSchedulingTest'
    cpp.write_text(fixture)
    subprocess.run(['c++', '-std=c++17', '-O0', '-g', '-Wall', '-Wextra',
                    str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    main()
