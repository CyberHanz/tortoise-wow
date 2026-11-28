// AI_PASS_SPLIT_DIAG_20261107: counters of src/game/Maps/AiSchedDiag.h.
#include "AiSchedDiag.h"

#include <cstdio>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    AiSchedDiag d;
    // Foreground execution buckets: <20us, 20-200us, 200us-2ms, >=2ms.
    for (unsigned us : { 0u, 19u, 20u, 199u, 200u, 1999u, 2000u, 50000u })
        d.OnFgExec(us);
    CHECK(d.fgHist[0] == 2 && d.fgHist[1] == 2 && d.fgHist[2] == 2 && d.fgHist[3] == 2);
    CHECK(d.fgMaxUs == 50000);
    d.OnFgExec(10000000000ull); // clamps, no overflow
    CHECK(d.fgMaxUs == 0xffffffffu);

    // Full and responsive passes are kept apart; the responsive pass has no
    // sort of its own (its sort time is counted as scan).
    d.OnPassSplit(false, 5000, 300, 7000, 120, 46000);
    d.OnPassSplit(false, 5200, 310, 6800, 118, 45000);
    d.OnPassSplit(true, 2000, 10, 400, 18, 2500);
    CHECK(d.fullPasses == 2 && d.respPasses == 1);
    CHECK(d.fullScanUs == 10200 && d.fullSortUs == 610 && d.fullFgUs == 13800 && d.fullFgN == 238 && d.fullPassUs == 91000);
    CHECK(d.respScanUs == 2010 && d.respFgUs == 400 && d.respFgN == 18 && d.respPassUs == 2500);

    // Reset clears the new counters with the rest of the window.
    d.Reset(123);
    CHECK(d.fullPasses == 0 && d.respPasses == 0 && d.fullScanUs == 0 && d.respPassUs == 0);
    CHECK(d.fgHist[0] == 0 && d.fgHist[3] == 0 && d.fgMaxUs == 0);

    std::printf("AiPassSplitDiagTest: %s (%d checks)\n", g_fail ? "FAIL" : "ALL PASS", g_checks);
    return g_fail ? 1 : 0;
}
