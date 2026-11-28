#pragma once

#include <cstdint>

// CLEANQUEST_PROGRESS_M4_20261025
// Pure rules for CleanQuestLog. The old HasProgress returned true for any
// quest with ObjectiveText, so "has progress" said nothing; drops then hit
// quests that really had collected items. Here progress is only real
// counts: items collected or kills/uses credited. Organic TESTBOTs only.

namespace ai
{
namespace clean_quest_progress
{
    constexpr int kObjectives = 4;

    struct Counts
    {
        std::uint32_t itemHave[kObjectives] = { 0, 0, 0, 0 };
        std::uint32_t itemNeed[kObjectives] = { 0, 0, 0, 0 };
        std::uint32_t killHave[kObjectives] = { 0, 0, 0, 0 };
        std::uint32_t killNeed[kObjectives] = { 0, 0, 0, 0 };
        // Carried ReqSource items of the quest (e.g. a looted pick still to be
        // used); not in the quest counters, but real collected progress.
        std::uint32_t sourceHave = 0;
    };

    inline bool HasRealProgress(Counts const& c)
    {
        for (int i = 0; i < kObjectives; ++i)
        {
            if (c.itemNeed[i] && c.itemHave[i] > 0)
                return true;
            if (c.killNeed[i] && c.killHave[i] > 0)
                return true;
        }
        return c.sourceHave > 0;
    }

    // Done fraction in permille (0..1000) over all counted objectives.
    inline std::uint32_t ProgressPermille(Counts const& c)
    {
        std::uint64_t have = 0, need = 0;
        for (int i = 0; i < kObjectives; ++i)
        {
            if (c.itemNeed[i])
            {
                need += c.itemNeed[i];
                have += c.itemHave[i] < c.itemNeed[i] ? c.itemHave[i] : c.itemNeed[i];
            }
            if (c.killNeed[i])
            {
                need += c.killNeed[i];
                have += c.killHave[i] < c.killNeed[i] ? c.killHave[i] : c.killNeed[i];
            }
        }
        return need ? std::uint32_t(have * 1000 / need) : 0;
    }

    // May CleanQuestLog drop this quest? Real progress is kept unless the
    // log is completely full and the caller is in a "with progress" pass.
    inline bool MayDrop(bool organic, bool realProgress, bool logFull, bool progressPass)
    {
        if (!organic)
            return true;            // legacy behaviour for other bots
        if (!realProgress)
            return true;
        return logFull && progressPass;
    }

    // How far a progress pass may drop for an organic bot: down to one free
    // slot, never further (legacy wantNum otherwise).
    inline std::uint32_t ProgressPassTarget(bool organic, std::uint32_t legacyWant, std::uint32_t logSize)
    {
        if (!organic)
            return legacyWant;
        std::uint32_t const keep = logSize ? logSize - 1 : 0;
        return legacyWant > keep ? legacyWant : keep;
    }
}
}
