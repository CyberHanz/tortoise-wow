// HUNTER_AMMO_FIX_C2_20261018: which purpose a travel report names.
#include "../../modules/mod-playerbots/src/playerbot/TravelReportPurpose.h"

#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace RP = ai::travel_report_purpose;

static void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

// TravelDestinationPurpose values (TravelValues.h), repeated here because
// the header is pure; ChooseTravelTargetAction.cpp static_asserts the mask.
constexpr uint32_t QuestGiver = 1u << 0;
constexpr uint32_t QuestObjective1 = 1u << 1;
constexpr uint32_t QuestObjective4 = 1u << 4;
constexpr uint32_t QuestTaker = 1u << 5;
constexpr uint32_t GenericRpg = 1u << 6;
constexpr uint32_t Trainer = 1u << 7;
constexpr uint32_t Vendor = 1u << 9;
constexpr uint32_t Grind = 1u << 12;
constexpr uint32_t Explore = 1u << 18;

static void TestQuestMask()
{
    Require(RP::QuestPurposeMask == (QuestGiver | QuestObjective1 | (1u << 2) | (1u << 3) | QuestObjective4 | QuestTaker),
        "the quest mask covers giver, the four objectives and taker");
    Require(RP::IsQuestPurpose(QuestTaker), "a quest taker is a quest purpose");
    Require(RP::IsQuestPurpose(QuestGiver), "a quest giver is a quest purpose");
    Require(RP::IsQuestPurpose(QuestObjective4), "an objective is a quest purpose");
    Require(!RP::IsQuestPurpose(Vendor), "a vendor is not a quest purpose");
    Require(!RP::IsQuestPurpose(GenericRpg), "rpg is not a quest purpose");
    Require(!RP::IsQuestPurpose(0), "the empty target has no quest purpose");
}

static void TestSearchKeepsItsPurpose()
{
    // The report right after a consumed search: unchanged behaviour.
    Require(RP::ChooseLabel(RP::ReportSource::Search, QuestTaker) == RP::LabelKind::SearchPurpose, "a fresh quest search reports its own purpose");
    Require(RP::ChooseLabel(RP::ReportSource::Search, Vendor) == RP::LabelKind::SearchPurpose, "a fresh ammo vendor search reports its own purpose");
    Require(RP::ChooseLabel(RP::ReportSource::Search, 0) == RP::LabelKind::SearchPurpose, "a fresh search is never relabelled");
}

static void TestOtherReportsUseTheDestination()
{
    // The Chote case: a failed ammo vendor search, then a refresh of the old
    // quest taker. That refresh is "quest", never the last search purpose.
    Require(RP::ChooseLabel(RP::ReportSource::Refresh, QuestTaker) == RP::LabelKind::Quest, "a refreshed quest taker is reported as quest");
    Require(RP::ChooseLabel(RP::ReportSource::GroupCopy, QuestObjective1) == RP::LabelKind::Quest, "a copied quest objective is reported as quest");
    Require(RP::ChooseLabel(RP::ReportSource::Command, QuestGiver) == RP::LabelKind::Quest, "go on a quest giver is reported as quest");

    Require(RP::ChooseLabel(RP::ReportSource::Refresh, Vendor) == RP::LabelKind::DestinationPurpose, "a refreshed vendor names its own purpose");
    Require(RP::ChooseLabel(RP::ReportSource::GroupCopy, Grind) == RP::LabelKind::DestinationPurpose, "a copied grind target names its own purpose");
    Require(RP::ChooseLabel(RP::ReportSource::Command, Trainer) == RP::LabelKind::DestinationPurpose, "go on a trainer names its own purpose");
    Require(RP::ChooseLabel(RP::ReportSource::Refresh, Explore) == RP::LabelKind::DestinationPurpose, "a refreshed explore point names its own purpose");
    Require(RP::ChooseLabel(RP::ReportSource::Reset, 0) == RP::LabelKind::DestinationPurpose, "a reset reports the empty target, not the last search");

    for (RP::ReportSource source : { RP::ReportSource::Refresh, RP::ReportSource::GroupCopy, RP::ReportSource::Reset, RP::ReportSource::Command })
        for (uint32_t bits : { 0u, QuestTaker, Vendor, GenericRpg })
            Require(RP::ChooseLabel(source, bits) != RP::LabelKind::SearchPurpose, "only a fresh search may use the stored search purpose");
}

int main()
{
    try
    {
        TestQuestMask();
        TestSearchKeepsItsPurpose();
        TestOtherReportsUseTheDestination();
        std::cout << "Travel report purpose passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Travel report purpose failed: " << error.what() << '\n';
        return 1;
    }
}
