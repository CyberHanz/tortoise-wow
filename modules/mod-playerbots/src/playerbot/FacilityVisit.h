#ifndef MANGOS_FACILITY_VISIT_H
#define MANGOS_FACILITY_VISIT_H

// FACILITY_VISIT_20261030
//
// A bot that travelled to a trainer, auctioneer, mailbox, vendor or repair NPC
// and reached it (travel status WORK) still had to win a weighted random rpg
// pick against every other npc in range (ChooseRpgTargetAction::GetTargets):
// the travel target only got x1.5. In a town that was a small chance. Measured
// 30 Oct (17:52-18:45, all bots that came within 10 yd): class trainer 60% no
// training, auction house 92% nothing posted, trade trainer 49%; afterwards the
// bot travelled to the next trainer of its class. The same trainer taught the
// same spells to another bot of the same class and level.
//
// Now, for every bot (TESTBOT and RNDBOT alike) on its own facility trip:
//  - during WORK, when the travel target npc has a usable facility action, it
//    is the rpg pick (at most MaxFocusRounds picks per visit); other npcs stay
//    only for a quest hand-in or an urgent
//    need (repair, healing, quest item use) - SideTargetAllowed.
//  - the facility action is named as the next rpg action, so a trivial rpg
//    action (emote, stay, work) cannot go first (RpgActionMultiplier).
//  - nothing changes when the npc has no usable action (nothing to train, no
//    money, nothing to post): no focus, no wait, the visit ends as before.
//  - not for a real player master, a forced trip or a group copy of a
//    leader's target: those keep their old behaviour.
//  - one "FacilityVisit" line in bot_events.csv when WORK ends: trigger state,
//    blocks, the facility actions run and their result.
//
// Standalone (no server headers): see tmp/facility-visit-20261030/tests.

#include <algorithm>
#include <cstdint>
#include <string>

namespace ai
{
namespace facility_visit
{
    enum class Kind : uint8_t
    {
        None,
        Trainer,
        Auctioneer,
        Mailbox,
        Vendor,
        Repair
    };

    // TravelDestinationPurpose bits (strategy/values/TravelValues.h, checked
    // there with static_assert).
    constexpr uint32_t PurposeTrainer = 1u << 7;
    constexpr uint32_t PurposeRepair = 1u << 8;
    constexpr uint32_t PurposeVendor = 1u << 9;
    constexpr uint32_t PurposeAH = 1u << 10;
    constexpr uint32_t PurposeMail = 1u << 11;

    inline Kind KindForPurpose(uint32_t purpose)
    {
        switch (purpose)
        {
            case PurposeTrainer: return Kind::Trainer;
            case PurposeRepair: return Kind::Repair;
            case PurposeVendor: return Kind::Vendor;
            case PurposeAH: return Kind::Auctioneer;
            case PurposeMail: return Kind::Mailbox;
            default: return Kind::None;
        }
    }

    inline char const* KindName(Kind kind)
    {
        switch (kind)
        {
            case Kind::Trainer: return "Trainer";
            case Kind::Auctioneer: return "Auctioneer";
            case Kind::Mailbox: return "Mailbox";
            case Kind::Vendor: return "Vendor";
            case Kind::Repair: return "Repair";
            default: return "None";
        }
    }

    // The action names the rpg sub actions hand to DoSpecificAction
    // (RpgSubActions.h ActionName()) for a facility.
    inline bool IsFacilityAction(std::string const& action)
    {
        return action == "trainer" || action == "ah" || action == "ah bid" || action == "mail" ||
            action == "sell" || action == "buy" || action == "repair";
    }

    struct FocusInput
    {
        bool enabled = true;
        Kind kind = Kind::None;
        bool working = false;          // travel status WORK
        bool forced = false;           // forced trip (guild meeting/order, pvp)
        bool groupCopy = false;        // copy of a group member's target
        bool realPlayerMaster = false; // a real player commands this bot
        uint32_t focusRounds = 0;      // rpg picks this visit already focused
    };

    // An npc that stays usable but is never actually used (cannot be reached,
    // keeps failing) is not focused forever: after this many focused rpg picks
    // in one WORK the old pick comes back. WORK itself still ends by its timer.
    constexpr uint32_t MaxFocusRounds = 12;

    // Same rule for every bot population; only the trip itself decides.
    inline bool FocusApplies(FocusInput const& in)
    {
        return in.enabled && in.kind != Kind::None && in.working && !in.forced && !in.groupCopy &&
            !in.realPlayerMaster && in.focusRounds < MaxFocusRounds;
    }

    // During focus a different npc stays a candidate only for these
    // (RpgSubActions.h GetRpgActionName()): a quest hand-in and urgent needs.
    inline bool SideTargetAllowed(std::string const& reason)
    {
        return reason == "handing in a quest at" || reason == "repairing at" ||
            reason == "healing" || reason == "using an item on";
    }

    // During focus: is this other candidate (relevance > 0, not the facility
    // npc) taken out of the pick? ChooseRpgTargetAction::GetTargets.
    inline bool DropForFocus(bool isFacilityNpc, float relevance, std::string const& reason)
    {
        return !isFacilityNpc && relevance > 0.0f && !SideTargetAllowed(reason);
    }

    // Normalised rpg relevance (ChooseRpgTargetAction::getMaxRelevance, then
    // the distance scaling): above 1 = a real action, 1 or less = trivial.
    inline bool HasUsableAction(float relevance)
    {
        return relevance > 1.0f;
    }

    enum class Check : uint8_t
    {
        Focused,        // travel target npc usable: picked over the rest
        NoActiveAction, // npc found, but no facility action is possible there
        NotCandidate    // npc not among the rpg candidates (range, ignore, crowd, ...)
    };

    inline std::string Clean(std::string text)
    {
        for (char& c : text)
        {
            if (c == ',' || c == '"' || c == ';' || c == '\n' || c == '\r')
                c = ' ';
        }
        if (text.size() > 60)
            text.resize(60);
        return text;
    }

    struct VisitState
    {
        bool active = false;
        Kind kind = Kind::None;
        int32_t entry = 0;
        bool focusEligible = false;
        uint32_t startMs = 0;
        uint32_t checks = 0;
        uint32_t focused = 0;
        uint32_t noAction = 0;
        uint32_t notCandidate = 0;
        uint32_t sideDropped = 0;
        uint32_t actions = 0;
        uint32_t actionSuccess = 0;
        std::string lastAction;
        std::string lastBlock;

        void Start(Kind visitKind, int32_t visitEntry, bool eligible, uint32_t nowMs)
        {
            *this = VisitState();
            active = visitKind != Kind::None;
            kind = visitKind;
            entry = visitEntry;
            focusEligible = eligible;
            startMs = nowMs;
        }

        void NoteCheck(Check check, std::string const& detail, uint32_t dropped)
        {
            if (!active)
                return;
            ++checks;
            switch (check)
            {
                case Check::Focused:
                    ++focused;
                    sideDropped += dropped;
                    break;
                case Check::NoActiveAction:
                    ++noAction;
                    lastBlock = "no_action:" + Clean(detail);
                    break;
                case Check::NotCandidate:
                    ++notCandidate;
                    lastBlock = "not_candidate:" + Clean(detail);
                    break;
            }
        }

        void NoteAction(std::string const& action, bool success)
        {
            if (!active)
                return;
            ++actions;
            if (success)
                ++actionSuccess;
            lastAction = Clean(action) + (success ? ":ok" : ":nothing");
        }

        // done: a facility action did something. failed: it ran and did
        // nothing (e.g. TrainerAction learned nothing). blocked: the npc was
        // seen, but not usable or not a candidate. no_rpg: no rpg evaluation
        // happened during WORK at all.
        char const* Result() const
        {
            if (actionSuccess)
                return "done";
            if (actions)
                return "failed";
            if (noAction || notCandidate)
                return "blocked";
            return "no_rpg";
        }

        std::string Summary(uint32_t nowMs, char const* endStatus) const
        {
            uint32_t const elapsed = nowMs >= startMs ? nowMs - startMs : 0;
            return std::string("result=") + Result() +
                ";focus=" + (focusEligible ? "1" : "0") +
                ";checks=" + std::to_string(checks) +
                ";focused=" + std::to_string(focused) +
                ";noaction=" + std::to_string(noAction) +
                ";notcand=" + std::to_string(notCandidate) +
                ";dropped=" + std::to_string(sideDropped) +
                ";actions=" + std::to_string(actions) +
                ";ok=" + std::to_string(actionSuccess) +
                ";last=" + (lastAction.empty() ? "-" : lastAction) +
                ";block=" + (lastBlock.empty() ? "-" : lastBlock) +
                ";end=" + (endStatus ? endStatus : "?") +
                ";ms=" + std::to_string(elapsed);
        }
    };
}
}

#endif
