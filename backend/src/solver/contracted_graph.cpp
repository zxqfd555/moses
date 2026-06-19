#include "moses/solver/contracted_graph.h"

#include <algorithm>
#include <limits>
#include <unordered_map>
#include <utility>

namespace NMoses {
    namespace {
        uint64_t UndirectedKey(uint32_t a, uint32_t b) {
            if (a > b) {
                std::swap(a, b);
            }
            return (static_cast<uint64_t>(a) << 32) | b;
        }
    } // namespace

    TContractedGraph TContractedGraph::Build(const TGraph& full,
                                             const std::unordered_set<uint32_t>& extraKeep) {
        const uint32_t fullN = static_cast<uint32_t>(full.NodeCount());

        // A node is collapsible only if it is a clean pass-through: exactly two
        // distinct neighbours. Everything else (intersections, dead-ends) is kept,
        // plus the explicitly requested nodes (anchors / start / goal).
        std::vector<char> keep(fullN, 0);
        for (uint32_t v = 0; v < fullN; ++v) {
            const auto edges = full.EdgesOf(v);
            const bool passThrough = (edges.size() == 2 && edges[0].To != edges[1].To);
            if (!passThrough) {
                keep[v] = 1;
            }
        }
        for (uint32_t k : extraKeep) {
            if (k < fullN) {
                keep[k] = 1;
            }
        }

        TContractedGraph cg;
        cg.FullToLocal.assign(fullN, kInvalid);
        for (uint32_t v = 0; v < fullN; ++v) {
            if (keep[v]) {
                cg.FullToLocal[v] = static_cast<uint32_t>(cg.KeepNodes.size());
                cg.KeepNodes.push_back(v);
                cg.Locations.push_back(full.NodeLocation(v));
            }
        }
        const size_t localN = cg.KeepNodes.size();

        // From every kept node, walk each incident chain until the next kept node,
        // recording the full sub-path. Each chain is walked once per direction, giving
        // the two directed contracted edges A* needs.
        std::vector<std::vector<TContractedEdge>> adj(localN);
        for (uint32_t lu = 0; lu < localN; ++lu) {
            const uint32_t u = cg.KeepNodes[lu];
            for (const TGraphEdge& e0 : full.EdgesOf(u)) {
                std::vector<uint32_t> sub;
                sub.push_back(u);
                sub.push_back(e0.To);
                float len = e0.LengthMeters;
                uint32_t prev = u, cur = e0.To;
                size_t guard = 0;
                while (!keep[cur] && guard++ <= fullN) {
                    const auto ce = full.EdgesOf(cur);  // cur is degree-2 here
                    const bool firstIsBack = (ce[0].To == prev);
                    const uint32_t nxt = firstIsBack ? ce[1].To : ce[0].To;
                    len += firstIsBack ? ce[1].LengthMeters : ce[0].LengthMeters;
                    prev = cur;
                    cur = nxt;
                    sub.push_back(cur);
                }

                TContractedEdge ce;
                ce.To = cg.FullToLocal[cur];
                ce.LengthMeters = len;
                ce.SubStart = static_cast<uint32_t>(cg.SubNodePool.size());
                ce.SubLen = static_cast<uint32_t>(sub.size());
                uint64_t key = std::numeric_limits<uint64_t>::max();
                for (size_t i = 0; i + 1 < sub.size(); ++i) {
                    key = std::min(key, UndirectedKey(sub[i], sub[i + 1]));
                }
                ce.Key = key;
                cg.SubNodePool.insert(cg.SubNodePool.end(), sub.begin(), sub.end());
                adj[lu].push_back(ce);
            }
        }

        cg.EdgeOffsets.assign(localN + 1, 0);
        for (size_t lu = 0; lu < localN; ++lu) {
            cg.EdgeOffsets[lu + 1] = cg.EdgeOffsets[lu] + static_cast<uint32_t>(adj[lu].size());
        }
        cg.Edges.reserve(cg.EdgeOffsets[localN]);
        for (size_t lu = 0; lu < localN; ++lu) {
            for (const TContractedEdge& e : adj[lu]) {
                cg.Edges.push_back(e);
            }
        }

        // Assign each undirected chain a DENSE id (both directed edges share a Key, so they
        // get the same ChainId). One-time hash pass at build; lets the per-search used-set
        // be an O(1) flag array indexed by ChainId instead of an unordered_set of 64-bit Keys.
        std::unordered_map<uint64_t, uint32_t> keyToChain;
        keyToChain.reserve(cg.Edges.size());
        for (TContractedEdge& e : cg.Edges) {
            const auto [it, inserted] =
                keyToChain.try_emplace(e.Key, static_cast<uint32_t>(keyToChain.size()));
            e.ChainId = it->second;
        }
        cg.NumChains = static_cast<uint32_t>(keyToChain.size());
        return cg;
    }

    void TContractedGraph::FillCosts(const TGraph& full, const TScoringConfig& cfg,
                                     double revisitPenalty) {
        for (TContractedEdge& e : Edges) {
            double cost = 0.0;
            for (uint32_t i = 0; i + 1 < e.SubLen; ++i) {
                const uint32_t a = SubNodePool[e.SubStart + i];
                const uint32_t b = SubNodePool[e.SubStart + i + 1];
                const auto edge = full.EdgeBetween(a, b);
                const double perMeter =
                    edge ? std::max(0.001, cfg.PerMeterScore(edge->Kind, edge->Attrs)) : 0.001;
                const double len = edge ? edge->LengthMeters : 0.0;
                cost += len / perMeter;
            }
            e.CostFirst = cost;
            e.CostAgain = cost * revisitPenalty;
        }
    }
} // namespace NMoses
