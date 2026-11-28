#pragma once

// TEMPLATE_RANGE_C1_20261025: template scans walk the templates that really
// exist instead of a fixed id range. Tortoise has gameobjects up to 7000035,
// creatures up to 2509000 and items up to 1985406; the old fixed limits
// (100000 / 100000 / 200000) silently dropped every template above them.
//
// The old limits survive below only as a legacy compatibility threshold for
// bots that are NOT organic TESTBOTs (RNDBOTs and the rest). Those bots keep
// exactly the data they had before. They are not a limit for organic
// TESTBOTs, which also get every existing template above the threshold.
//
// Pure helpers (no core headers) so standalone tests can include this file.

#include <cstdint>
#include <list>
#include <vector>

namespace ai
{
namespace template_range
{
    // Legacy compatibility thresholds for the RNDBOT gate only.
    constexpr std::uint32_t kLegacyRndbotCreatureBound = 100000;
    constexpr std::uint32_t kLegacyRndbotGameObjectBound = 200000;
    constexpr std::uint32_t kLegacyRndbotItemBound = 100000;

    inline bool IsLegacyCreatureEntry(std::uint32_t entry) { return entry < kLegacyRndbotCreatureBound; }
    inline bool IsLegacyGameObjectEntry(std::uint32_t entry) { return entry < kLegacyRndbotGameObjectBound; }
    inline bool IsLegacyItemEntry(std::uint32_t entry) { return entry < kLegacyRndbotItemBound; }

    // Travel/drop-map entries: creatures positive, gameobjects negative.
    inline bool IsLegacySignedEntry(std::int32_t entry)
    {
        if (entry >= 0)
            return IsLegacyCreatureEntry(std::uint32_t(entry));
        // -(INT32_MIN) does not fit; such an id is far above any threshold.
        if (entry == INT32_MIN)
            return false;
        return IsLegacyGameObjectEntry(std::uint32_t(-entry));
    }

    // The existing entries at or above a legacy threshold, in the order given
    // (callers pass the sorted template ids).
    inline std::vector<std::uint32_t> ExtensionEntries(std::vector<std::uint32_t> const& sortedEntries, std::uint32_t legacyBound)
    {
        std::vector<std::uint32_t> result;
        for (std::uint32_t entry : sortedEntries)
            if (entry >= legacyBound)
                result.push_back(entry);
        return result;
    }

    // Who sees data above the legacy threshold: organic TESTBOTs only.
    inline bool SeesExtension(bool organicTestbot) { return organicTestbot; }

    // Legacy list first (unchanged order), then the extension.
    template<class L>
    L Concat(L legacy, L const& extension)
    {
        legacy.insert(legacy.end(), extension.begin(), extension.end());
        return legacy;
    }

    // Relation flags the full template range adds on top of the legacy map.
    // Bits the legacy map already has stay with the shared destination.
    inline std::uint32_t ExtraFlags(std::uint32_t legacyFlags, std::uint32_t fullFlags)
    {
        return fullFlags & ~legacyFlags;
    }

    // A destination is visible to a bot unless it is organic-only and the
    // bot is not an organic TESTBOT.
    inline bool DestinationVisible(bool organicOnlyDestination, bool organicTestbot)
    {
        return !organicOnlyDestination || organicTestbot;
    }
}
}
