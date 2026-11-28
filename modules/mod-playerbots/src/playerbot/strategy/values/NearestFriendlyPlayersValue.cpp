
#include "playerbot/playerbot.h"
#include "NearestFriendlyPlayersValue.h"
#include "playerbot/PartySearchDiag.h"

#include "Maps/GridNotifiers.h"
#include "Maps/GridNotifiersImpl.h"
#include "Maps/CellImpl.h"

using namespace ai;
using namespace MaNGOS;

namespace
{
    // AI_NEAREST_PLAYERS_OPT_20261109: collect world players directly in the unit list.
    class FriendlyPlayerVisitor
    {
    public:
        FriendlyPlayerVisitor(std::list<Unit*>& targets, AnyFriendlyUnitInObjectRangeCheck& check)
            : targets(targets), check(check) {}

        void Visit(PlayerMapType& players)
        {
            for (auto& ref : players)
                if (Player* player = ref.getSource(); check(player))
                    targets.push_back(player);
        }

        template<class T>
        void Visit(GridRefManager<T>&) {}

    private:
        std::list<Unit*>& targets;
        AnyFriendlyUnitInObjectRangeCheck& check;
    };
}

void NearestFriendlyPlayersValue::FindUnits(std::list<Unit*> &targets)
{
    party_search_diag::Timer gridVisit(party_search_diag::NearbyScan);
    AnyFriendlyUnitInObjectRangeCheck u_check(bot, range);
    FriendlyPlayerVisitor searcher(targets, u_check);
    Cell::VisitWorldObjects(bot, searcher, range, true);
}

bool NearestFriendlyPlayersValue::AcceptUnit(Unit* unit)
{
    ObjectGuid guid = unit->GetObjectGuid();
    return guid.IsPlayer() && guid != ai->GetBot()->GetObjectGuid();
}
