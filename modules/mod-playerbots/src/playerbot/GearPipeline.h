#pragma once

// GEAR_PIPELINE_W1_20261124. Existing weights, with one ordering for a slot
// or a complete hand set. Equal value never displaces a worn configuration.
#include <cstdint>

namespace ai { namespace gear_pipeline
{
    struct Score
    {
        std::uint64_t weight = 0;
        std::uint32_t quality = 0;
        std::uint32_t level = 0;
    };

    inline Score Add(Score a, Score b)
    {
        return { a.weight + b.weight, a.quality + b.quality, a.level + b.level };
    }

    inline int Compare(Score a, Score b)
    {
        if (a.weight != b.weight) return a.weight > b.weight ? 1 : -1;
        if (a.quality != b.quality) return a.quality > b.quality ? 1 : -1;
        if (a.level != b.level) return a.level > b.level ? 1 : -1;
        return 0;
    }
} }
