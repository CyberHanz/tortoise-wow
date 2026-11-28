// TRIGGER_RELEVANCE_CACHE_20261114: native TriggerNode and NextAction with no bot or world.
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>

namespace ai
{
using std::va_list;
using uint32 = std::uint32_t;
#include "NativeNextAction.inc"
#include "NativeNextActionMethods.inc"

class Trigger
{
public:
    NextAction** getHandlers()
    {
        return new NextAction*[2]{new NextAction("dynamic", 100.f), nullptr};
    }
};

#include "NativeTriggerNode.inc"
#include "NativeTriggerNodeMethods.inc"
}

namespace
{
using ai::NextAction;
using ai::TriggerNode;

float LegacyScan(NextAction* const* handlers, bool& known)
{
    known = false;
    float best = 0.f;
    if (!handlers)
        return best;
    for (int i = 0; handlers[i]; ++i)
    {
        float const r = handlers[i]->getRelevance();
        if (!known || r > best)
            best = r;
        known = true;
    }
    return best;
}

bool CheckResult(char const* label, TriggerNode const& node, float expected, bool expectedKnown)
{
    bool known = !expectedKnown;
    float const actual = node.getMaxOwnHandlerRelevance(known);
    // Bitwise comparison distinguishes signed zero and handles a leading NaN.
    if (known == expectedKnown && std::memcmp(&actual, &expected, sizeof(float)) == 0)
        return true;

    std::fprintf(stderr, "%s: expected %a (known=%d), got %a (known=%d)\n",
        label, double(expected), expectedKnown, double(actual), known);
    return false;
}

bool CheckBothConstructors(char const* label, std::initializer_list<NextAction> actions)
{
    auto** handlers = new NextAction*[actions.size() + 1];
    std::size_t i = 0;
    for (NextAction const& action : actions)
        handlers[i++] = new NextAction(action);
    handlers[i] = nullptr;

    bool known;
    float const expected = LegacyScan(handlers, known);
    TriggerNode pointerNode(label, handlers);
    TriggerNode listNode(label, actions);
    bool const pointerMatches = CheckResult(label, pointerNode, expected, known);
    bool const listMatches = CheckResult(label, listNode, expected, known);
    return pointerMatches && listMatches;
}

bool CheckDynamicHandlers()
{
    ai::Trigger trigger;
    TriggerNode node("dynamic only");
    node.setTrigger(&trigger);
    NextAction** merged = node.getHandlers();
    bool const dynamicHandlerPresent = merged[0] && merged[0]->getRelevance() == 100.f;
    NextAction::destroy(merged);
    return CheckResult("dynamic handler excluded", node, 0.f, false) && dynamicHandlerPresent;
}
}

int main()
{
    float const nan = std::numeric_limits<float>::quiet_NaN();
    float const infinity = std::numeric_limits<float>::infinity();
    TriggerNode const noArray("no handlers");
    bool ok = CheckResult("null array", noArray, 0.f, false);
    ok &= CheckBothConstructors("empty arrays", {});
    ok &= CheckBothConstructors("single negative", {{"first", -7.f}});
    ok &= CheckBothConstructors("all negative", {{"first", -7.f}, {"best", -1.f}, {"last", -3.f}});
    ok &= CheckBothConstructors("later maximum", {{"first", 3.f}, {"best", 8.f}, {"tie", 8.f}});
    ok &= CheckBothConstructors("negative zero first", {{"first", -0.f}, {"second", 0.f}});
    ok &= CheckBothConstructors("positive zero first", {{"first", 0.f}, {"second", -0.f}});
    ok &= CheckBothConstructors("NaN first", {{"first", nan}, {"second", 10.f}});
    ok &= CheckBothConstructors("NaN later", {{"first", -2.f}, {"second", nan}, {"last", -1.f}});
    ok &= CheckBothConstructors("infinities", {{"first", -infinity}, {"second", infinity}, {"last", 10.f}});
    ok &= CheckDynamicHandlers();
    return ok ? 0 : 1;
}
