#pragma once

// TEMP UC_NO_ROUTE_DIAG_20261108. Owner-thread observation only; no probes.
#include <cstdio>
#include <cstring>
#include <string>

namespace uc_route_diag
{
    struct Capture
    {
        std::string text;
        std::string decisions;
        bool truncated = false;
        unsigned collisionChecks = 0;
        unsigned heightChecks = 0;
    };
    inline thread_local Capture* current = nullptr;
    struct Scope
    {
        Capture* previous;
        explicit Scope(Capture* capture) : previous(current) { current = capture; }
        ~Scope() { current = previous; }
    };
    template<class... Args> inline void Note(char const* format, Args... args)
    {
        if (!current) return;
        if (std::strncmp(format, "native_collision", 16) == 0 ||
            std::strncmp(format, "swim_collision", 14) == 0 ||
            std::strncmp(format, "snap_los", 8) == 0) ++current->collisionChecks;
        if (std::strncmp(format, "poly_lookup ref=", 16) == 0) ++current->heightChecks;
        bool const decision = std::strncmp(format, "candidate=", 10) == 0 ||
            std::strncmp(format, "pair ", 5) == 0 || std::strncmp(format, "reject=graph", 12) == 0 ||
            std::strncmp(format, "reject=start_connection", 23) == 0 ||
            std::strncmp(format, "reject=end_connection", 21) == 0 ||
            std::strncmp(format, "reject=no_candidates", 20) == 0;
        std::string& output = decision ? current->decisions : current->text;
        if (output.size() >= 12000u) { current->truncated = true; return; }
        char buffer[512];
        std::snprintf(buffer, sizeof(buffer), format, args...);
        output += buffer;
        output += ';';
        // Keep pair identity next to its native observations as well.
        if (decision && std::strncmp(format, "pair ", 5) == 0 && current->text.size() < 12000)
        {
            current->text += buffer;
            current->text += ';';
        }
    }
}
