#include "moses/solver/leg_router.h"

#include <algorithm>
#include <chrono>
#include <limits>

#include "moses/algorithms/astar.h"
#include "moses/algorithms/dijkstra.h"
#include "moses/util/stage_profile.h"

namespace NMoses {
    namespace {
        constexpr double kInf = std::numeric_limits<double>::infinity();

        uint64_t LegKey(uint32_t a, uint32_t b) {
            return (static_cast<uint64_t>(a) << 32) | b;
        }
    } // namespace

    TLegRouter::TLegRouter(const TGraph& full, const TScoringConfig& cfg,
                           const std::vector<uint32_t>& anchorNodes, double revisitPenalty) {
        // Contract the graph, keeping the anchors so every leg can start/end exactly.
        std::unordered_set<uint32_t> keep(anchorNodes.begin(), anchorNodes.end());
        Cg_ = TContractedGraph::Build(full, keep);
        Cg_.FillCosts(full, cfg, revisitPenalty);

        // Anchors as (deduplicated) local ids.
        for (uint32_t fullId : anchorNodes) {
            Anchors_.push_back(Cg_.Local(fullId));
        }
        std::sort(Anchors_.begin(), Anchors_.end());
        Anchors_.erase(std::unique(Anchors_.begin(), Anchors_.end()), Anchors_.end());
        for (size_t i = 0; i < Anchors_.size(); ++i) {
            AnchorIx_[Anchors_[i]] = i;
        }
        const auto dijkstraStart = std::chrono::steady_clock::now();
        BuildTrees();
        BuildMeters();
        DijkstraMicros_ = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - dijkstraStart)
                .count());
    }

    // One Dijkstra per anchor: its tree gives the free path to every other anchor (no
    // A*), and its distance array is the exact heuristic for A* legs aimed at it.
    void TLegRouter::BuildTrees() {
        DistTo_.resize(Anchors_.size());
        for (size_t i = 0; i < Anchors_.size(); ++i) {
            const TTree tree = Dijkstra(Anchors_[i]);
            DistTo_[i] = tree.Dist;  // dist from anchor i == dist to it (symmetric graph)
            for (size_t j = 0; j < Anchors_.size(); ++j) {
                if (i != j) {
                    FreeLegs_[LegKey(Anchors_[i], Anchors_[j])] =
                        Reconstruct(tree, Anchors_[i], Anchors_[j]);
                }
            }
        }
    }

    TLegRouter::TTree TLegRouter::Dijkstra(uint32_t source) const {
        const size_t n = Cg_.NodeCount();
        TTree t;
        t.Dist.assign(n, kInf);
        t.CameFrom.assign(n, TContractedGraph::kInvalid);  // non-empty -> track path
        // Free legs only need anchor endpoints, and the A* heuristic falls back to 0
        // (Dijkstra) for any node left INF — so we can stop once every anchor is settled
        // instead of sweeping the whole graph.
        size_t settled = 0;
        const auto weight = [](const TContractedEdge& e) { return e.CostFirst; };
        const auto stopAfter = [&](uint32_t u) {
            return AnchorIx_.count(u) != 0 && ++settled == Anchors_.size();
        };
        NMoses::Dijkstra(TDijkstraContext{Cg_, source, weight, stopAfter, t.Dist, t.CameFrom, DijkstraHeap_});
        return t;
    }

    // A second Dijkstra per anchor, this time minimising PHYSICAL length, fills the
    // anchor<->anchor metre matrix used to prune over-long DFS prefixes. Length-only
    // distances differ from the attractiveness-cost trees above, so they need their own
    // pass — but each run stops as soon as every anchor is settled.
    void TLegRouter::BuildMeters() {
        AnchorMeters_.assign(Anchors_.size(), std::vector<double>(Anchors_.size(), kInf));
        for (size_t i = 0; i < Anchors_.size(); ++i) {
            const std::vector<double> dist = DijkstraMeters(Anchors_[i]);
            for (size_t j = 0; j < Anchors_.size(); ++j) {
                AnchorMeters_[i][j] = dist[Anchors_[j]];
            }
        }
    }

    // Free shortest-length distances from `source` to every node, stopping early once
    // all anchors are settled (we only ever read anchor entries). Distance-only, so it
    // passes an empty CameFrom and skips predecessor tracking.
    std::vector<double> TLegRouter::DijkstraMeters(uint32_t source) const {
        std::vector<double> dist(Cg_.NodeCount(), kInf);
        std::vector<uint32_t> noPath;
        size_t settled = 0;
        const auto weight = [](const TContractedEdge& e) {
            return static_cast<double>(e.LengthMeters);
        };
        const auto stopAfter = [&](uint32_t u) {
            return AnchorIx_.count(u) != 0 && ++settled == Anchors_.size();
        };
        NMoses::Dijkstra(TDijkstraContext{Cg_, source, weight, stopAfter, dist, noPath, DijkstraHeap_});
        return dist;
    }

    double TLegRouter::FreeMeters(uint32_t fromLocal, uint32_t toLocal) const {
        return AnchorMeters_[AnchorIx_.at(fromLocal)][AnchorIx_.at(toLocal)];
    }

    // The cheapest from->to edge under `used` — by reference, never a pointer. With an
    // empty `used` this is the min-CostFirst edge, i.e. exactly the one a free Dijkstra
    // relaxed (first strict minimum, matching the tree's predecessor choice).
    const TContractedEdge& TLegRouter::CheapestEdge(uint32_t fromLocal, uint32_t toLocal,
                                                    const TUsedChains& used) const {
        const auto edges = Cg_.EdgesOf(fromLocal);
        size_t best = 0;
        double bestCost = kInf;
        for (size_t k = 0; k < edges.size(); ++k) {
            if (edges[k].To != toLocal) {
                continue;
            }
            const double c = used.Has(edges[k].ChainId) ? edges[k].CostAgain : edges[k].CostFirst;
            if (c < bestCost) {
                bestCost = c;
                best = k;
            }
        }
        return edges[best];
    }

    // Walk the tree's predecessors from target back to source, then expand each chain to
    // full node ids (in source->target order) and collect the chain keys.
    TLeg TLegRouter::Reconstruct(const TTree& tree, uint32_t source, uint32_t target) const {
        TLeg leg;
        if (tree.Dist[target] == kInf) {
            return leg;  // unreachable
        }
        leg.Found = true;
        std::vector<uint32_t> nodes;  // local ids, target..source then reversed
        for (uint32_t cur = target; cur != source; cur = tree.CameFrom[cur]) {
            nodes.push_back(cur);
        }
        nodes.push_back(source);
        std::reverse(nodes.begin(), nodes.end());  // source..target order

        const TUsedChains noPenalty;  // the free tree relaxed on CostFirst
        leg.FullNodes.push_back(Cg_.Full(source));
        for (size_t i = 0; i + 1 < nodes.size(); ++i) {
            const TContractedEdge& e = CheapestEdge(nodes[i], nodes[i + 1], noPenalty);
            const auto sub = Cg_.SubNodes(e);  // full ids, this edge's source->target direction
            for (size_t k = 1; k < sub.size(); ++k) {
                leg.FullNodes.push_back(sub[k]);
            }
            leg.ChainIds.push_back(e.ChainId);
        }
        return leg;
    }

    const TLeg& TLegRouter::FreeLeg(uint32_t fromLocal, uint32_t toLocal) const {
        return FreeLegs_.at(LegKey(fromLocal, toLocal));
    }

    bool TLegRouter::Retraces(const TLeg& leg, const TUsedChains& used) {
        return std::any_of(leg.ChainIds.begin(), leg.ChainIds.end(),
                           [&](uint32_t id) { return used.Has(id); });
    }

    TLeg TLegRouter::Route(uint32_t fromLocal, uint32_t toLocal, const TUsedChains& used) {
        TScopedStageTimer legTimer(StageProfile().LegRouteNs);
        const TLeg& freeLeg = FreeLeg(fromLocal, toLocal);
        if (!freeLeg.Found || !Retraces(freeLeg, used)) {
            return freeLeg;  // free path is the optimum here (no penalty bites)
        }
        ++AStarCalls_;
        TScopedStageTimer aStarTimer(StageProfile().AStarNs);
        return PenalisedLeg(fromLocal, toLocal, used);
    }

    // A* on the contracted graph with the revisit penalty, using the exact free
    // distance-to-target as a tight admissible heuristic, then expand to full nodes.
    // The tree is truncated once all anchors are settled, so a node beyond that frontier
    // has INF distance — fall back to 0 there (still admissible; A* just degrades to
    // Dijkstra for those rare far nodes, which lie off the penalised corridor anyway).
    TLeg TLegRouter::PenalisedLeg(uint32_t fromLocal, uint32_t toLocal, const TUsedChains& used) {
        const std::vector<double>& hToTarget = DistTo_[AnchorIx_.at(toLocal)];
        const auto edgeCost = [&](uint32_t, const TContractedEdge& e) {
            return used.Has(e.ChainId) ? e.CostAgain : e.CostFirst;
        };
        const auto heuristic = [&](uint32_t node) {
            const double h = hToTarget[node];
            return h == kInf ? 0.0 : h;  // off-frontier -> Dijkstra fallback
        };
        TPathResult& r = AStarResult_;  // reused buffer; AStar clears+refills it
        {
            TScopedStageTimer t(StageProfile().AStarSearchNs);
            AStar(TAStarContext{Cg_, fromLocal, toLocal, edgeCost, heuristic, AStarScratch_}, r);
        }
        StageProfile().AStarExpansions += r.Expansions;
        StageProfile().AStarRelaxations += r.Relaxations;

        TLeg leg;
        if (!r.Found) {
            return leg;
        }
        TScopedStageTimer reconTimer(StageProfile().AStarReconNs);
        leg.Found = true;
        leg.FullNodes.push_back(Cg_.Full(r.Nodes.front()));
        for (size_t i = 0; i + 1 < r.Nodes.size(); ++i) {
            // `used` is fixed within a leg, so the edge A* relaxed each hop with is the
            // min-effective-cost a->b edge — pick it again (by reference) for its geometry.
            const TContractedEdge& e = CheapestEdge(r.Nodes[i], r.Nodes[i + 1], used);
            const auto sub = Cg_.SubNodes(e);
            for (size_t k = 1; k < sub.size(); ++k) {
                leg.FullNodes.push_back(sub[k]);
            }
            leg.ChainIds.push_back(e.ChainId);
        }
        return leg;
    }
} // namespace NMoses
