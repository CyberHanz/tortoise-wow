
#include "playerbot/playerbot.h"
#include "EmoteStrategy.h"
#include "playerbot/PlayerbotAIConfig.h"

using namespace ai;

void EmoteStrategy::InitNonCombatTriggers(std::list<TriggerNode*> &triggers)
{
    // BOT_CHAT_BUDGET_FIX_20261019: restored. With no parameter EmoteAction
    // picks from the animation map and calls Emote(target, emote) without
    // textEmote, so this is an animation, not chat text. The "seldom" ->
    // talk text emotes below stay off.
    triggers.push_back(new TriggerNode(
        "random",
        NextAction::array(0, new NextAction("emote", 0.5f), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("suggest what to do", 1.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "often",
        NextAction::array(0, new NextAction("suggest trade", 1.0f), NULL)));

    if (sPlayerbotAIConfig.enableGreet)
    {
        triggers.push_back(new TriggerNode(
            "new player nearby",
            NextAction::array(0, new NextAction("greet", 1.0f), NULL)));
    }

    // BOT_CHAT_BUDGET_20261019: "seldom" -> talk called TalkAction::GetRandomEmote,
    // which sends TEXTEMOTE_TALK / TALKEX / TALKQ. The client renders those as
    // "wants to talk things over with ...", an excited-talk line, and
    // "wants to know the meaning of life". No reply is owed, so it stays off.

    triggers.push_back(new TriggerNode(
        "receive text emote",
        NextAction::array(0, new NextAction("emote", 10.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "receive emote",
        NextAction::array(0, new NextAction("emote", 10.0f), NULL)));

    triggers.push_back(new TriggerNode(
        "random",
        NextAction::array(0, new NextAction("mount anim", 1.0f), NULL)));
}
