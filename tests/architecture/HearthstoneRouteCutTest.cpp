// HEARTHSTONE_ROUTE_CUT_FIX_20261119 regression test (standalone, C++17).
//
// Models TravelPath::UpcommingSpecialMovement's teleport cut and the
// HandleSpecialMovement condition with synthetic paths only (no coordinates):
// a hearthstone leg is two NODE_TELEPORT points (departure T0, arrival T1)
// with entry 8690; HandleSpecialMovement casts only when the point after the
// path front is a NODE_TELEPORT point with an entry.
#include "../../modules/mod-playerbots/src/playerbot/TeleportPathCut.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

using namespace teleport_path_cut;

namespace
{
    enum class T { PrePath, Path, Teleport };
    struct P { T type; std::uint32_t entry; };

    // Front after the cut, then the HandleSpecialMovement teleport test.
    bool Casts(std::vector<P> path, std::size_t startIdx, bool fixed)
    {
        std::size_t const nextIdx = startIdx + 1 < path.size() ? startIdx + 1 : startIdx;
        if (path[nextIdx].type != T::Teleport)
            return false; // not the teleport branch of UpcommingSpecialMovement
        std::size_t front = nextIdx;
        if (fixed && ForTeleport(path[startIdx].type == T::Teleport, path[startIdx].entry, path[nextIdx].entry) == Cut::Start)
            front = startIdx;
        path.erase(path.begin(), path.begin() + front);
        return path.size() > 1 && path[1].type == T::Teleport && path[1].entry != 0;
    }
}

int main()
{
    std::uint32_t const hs = 8690, tele = 3567;

    // getFullPath hearthstone branch: route starts at the bot (no walkable
    // point before T0), getNextPoint returns T0. Old cut: no cast.
    std::vector<P> atBot = { { T::Teleport, hs }, { T::Teleport, hs }, { T::Path, 0 }, { T::Path, 0 } };
    CHECK(!Casts(atBot, 0, false));
    CHECK(Casts(atBot, 0, true));

    // Short pre-path to the start node, within reactDistance: getNextPoint
    // stops on T0 (TELEPORT -> TELEPORT, same entry). Old cut: no cast.
    std::vector<P> nearNode = { { T::PrePath, 0 }, { T::PrePath, 0 }, { T::Teleport, hs }, { T::Teleport, hs }, { T::Path, 0 } };
    CHECK(!Casts(nearNode, 2, false));
    CHECK(Casts(nearNode, 2, true));

    // Far from T0: startP is a walk point, nextP = T0. Both cuts cast
    // (unchanged behaviour).
    CHECK(Casts(nearNode, 1, false));
    CHECK(Casts(nearNode, 1, true));
    CHECK(ForTeleport(false, 0, hs) == Cut::Next);

    // Other teleport spells take the same leg shape.
    std::vector<P> mage = { { T::Teleport, tele }, { T::Teleport, tele }, { T::Path, 0 } };
    CHECK(Casts(mage, 0, true));

    // Two different teleport legs back to back: the arrival of the first is
    // not kept as a departure of the second.
    CHECK(ForTeleport(true, hs, tele) == Cut::Next);

    // Last point of the path (startP == nextP): unchanged.
    CHECK(ForTeleport(true, hs, hs) == Cut::Start);

    std::cout << "HearthstoneRouteCutTest OK\n";
    return 0;
}
