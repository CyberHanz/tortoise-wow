#ifndef MANGOS_TRAVEL_REPORT_PURPOSE_H
#define MANGOS_TRAVEL_REPORT_PURPOSE_H

#include <cstdint>

// HUNTER_AMMO_FIX_C2_20261018: which purpose a travel report (chat line and
// the last column of travel_map.csv) names.
//
// "future travel purpose" describes the destination search that was started
// last. It is only true for the target that search produced. A refresh of
// the current target, a target copied from a group member, a reset or a "go"
// command report a target that did not come from that search; before this
// fix they printed whatever the last search was for (a failed "ammo vendor"
// search, followed by a refresh of an old quest taker, was logged as
// "ammo vendor"). Those reports now name the purpose of the destination
// itself. Pure decisions only - no MaNGOS types - so the architecture test
// includes this header directly.
namespace ai
{
namespace travel_report_purpose
{
    // TravelDestinationPurpose bits 0..5: QuestGiver, QuestObjective1-4,
    // QuestTaker. ChooseTravelTargetAction.cpp static_asserts the value.
    constexpr uint32_t QuestPurposeMask = 0x3Fu;

    enum class ReportSource : uint8_t
    {
        Search,     // right after ChooseTravelTargetAction consumed a search
        Refresh,    // RefreshTravelTargetAction: same destination, new point
        GroupCopy,  // ChooseGroupTravelTargetAction: a member's target
        Reset,      // ResetTargetAction: the empty target
        Command     // "go" / where-to-go report of the current target
    };

    enum class LabelKind : uint8_t
    {
        SearchPurpose,      // the stored "future travel purpose"
        Quest,              // "quest", the label quest searches already use
        DestinationPurpose  // the destination's own TravelDestinationPurpose name
    };

    inline bool IsQuestPurpose(uint32_t destinationPurposeBits)
    {
        return (destinationPurposeBits & QuestPurposeMask) != 0;
    }

    inline LabelKind ChooseLabel(ReportSource source, uint32_t destinationPurposeBits)
    {
        if (source == ReportSource::Search)
            return LabelKind::SearchPurpose;
        if (IsQuestPurpose(destinationPurposeBits))
            return LabelKind::Quest;
        return LabelKind::DestinationPurpose;
    }
}
}

#endif
