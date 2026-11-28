#pragma once
// TRAVEL_GRAPH_CONNECT_20261101 (G2d): coverage nodes must join the main travel network in BOTH directions.
//
// The G2c coverage pass links each new node to its 8 nearest nodes. Where those are cluster siblings or
// paths that end at a cliff, a node can get a way in but no way out (or neither). This pass:
//   1. finds the largest strongly connected component of the continent graph (the network every bot uses),
//   2. for each coverage node outside it, tries further nodes of that component, nearest first, within a
//      radius and an attempt budget, until the node has a walk link out to AND in from the component,
//   3. reports the nodes that still are not in the component, so the caller can drop them (pre-patch
//      behaviour there: no node, the nearest real node is used).
// Header-only and free of server types, so tests/connect_proof.cpp runs the exact same code on the
// real navmesh results offline.

#include <algorithm>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ai
{
namespace travel_connect
{
    // Largest strongly connected component (iterative Tarjan). out(v, list) appends v's successors;
    // successors outside `nodes` are ignored.
    template <class T>
    std::unordered_set<T> LargestScc(std::vector<T> const& nodes, std::function<void(T, std::vector<T>&)> const& out)
    {
        std::unordered_map<T, uint32_t> index, low;
        std::unordered_set<T> member(nodes.begin(), nodes.end()), onStack;
        std::unordered_map<T, std::vector<T>> succ;
        std::vector<T> stack;
        std::unordered_set<T> best;
        uint32_t next = 0;

        for (T const& root : nodes)
        {
            if (index.count(root))
                continue;
            std::vector<std::pair<T, size_t>> work{ { root, 0 } };
            while (!work.empty())
            {
                T const v = work.back().first;
                size_t const pi = work.back().second;
                work.pop_back();
                if (pi == 0)
                {
                    index[v] = low[v] = next++;
                    stack.push_back(v);
                    onStack.insert(v);
                    std::vector<T>& s = succ[v];
                    out(v, s);
                    s.erase(std::remove_if(s.begin(), s.end(), [&](T const& w) { return !member.count(w); }), s.end());
                }
                std::vector<T> const& s = succ[v];
                bool descended = false;
                for (size_t k = pi; k < s.size(); ++k)
                {
                    T const& w = s[k];
                    if (!index.count(w))
                    {
                        work.emplace_back(v, k + 1);
                        work.emplace_back(w, 0);
                        descended = true;
                        break;
                    }
                    if (onStack.count(w))
                        low[v] = std::min(low[v], index[w]);
                }
                if (descended)
                    continue;
                if (low[v] == index[v])
                {
                    std::unordered_set<T> comp;
                    while (true)
                    {
                        T const w = stack.back();
                        stack.pop_back();
                        onStack.erase(w);
                        comp.insert(w);
                        if (w == v)
                            break;
                    }
                    if (comp.size() > best.size())
                        best.swap(comp);
                }
                if (!work.empty())
                {
                    T const& u = work.back().first;
                    low[u] = std::min(low[u], low[v]);
                }
            }
        }
        return best;
    }

    struct ConnectStats
    {
        uint32_t outside = 0;     // pending nodes outside the main component before the pass
        uint32_t attempts = 0;    // node pairs tried (each = one path build per direction)
        uint32_t linksOut = 0;    // walk links added pending -> main
        uint32_t linksIn = 0;     // walk links added main -> pending
        uint32_t connected = 0;   // outside before, inside after
    };

    // pending:    the coverage nodes of this startup.
    // mainScc:    recomputes the main component of the current graph.
    // candidates: nodes of `main` to try for `node`, nearest first (radius and filters applied by the caller,
    //             pairs already tried excluded).
    // link:       builds the walk path both ways and keeps only the directions the navmesh supports;
    //             returns { node -> other linked, other -> node linked }.
    // Returns the pending nodes that are still outside the main component.
    template <class T>
    std::vector<T> ConnectToMain(std::vector<T> const& pending,
        std::function<std::unordered_set<T>()> const& mainScc,
        std::function<std::vector<T>(T, std::unordered_set<T> const&)> const& candidates,
        std::function<std::pair<bool, bool>(T, T)> const& link,
        uint32_t maxAttempts, ConnectStats& stats)
    {
        std::unordered_set<T> main = mainScc();
        std::vector<T> outside;
        for (T const& n : pending)
            if (!main.count(n))
                outside.push_back(n);
        stats.outside = uint32_t(outside.size());

        for (T const& n : outside)
        {
            if (main.count(n))          // joined through a sibling linked earlier in this pass
                continue;
            bool out = false, in = false, changed = false;
            uint32_t tries = 0;
            for (T const& c : candidates(n, main))
            {
                if (tries++ >= maxAttempts)
                    break;
                ++stats.attempts;
                std::pair<bool, bool> const r = link(n, c);
                stats.linksOut += r.first;
                stats.linksIn += r.second;
                out = out || r.first;
                in = in || r.second;
                changed = changed || r.first || r.second;
                if (out && in)
                    break;
            }
            if (changed)
                main = mainScc();
        }

        std::vector<T> still;
        for (T const& n : outside)
            if (main.count(n))
                ++stats.connected;
            else
                still.push_back(n);
        return still;
    }
}
}
