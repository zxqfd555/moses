#include "moses/solver/poi_combination.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

#include "moses/solver/incremental_scorer.h"
#include "moses/solver/leg_router.h"
#include "moses/solver/scorer.h"
#include "moses/util/geo.h"
#include "moses/util/stage_profile.h"

namespace NMoses {
    namespace {
        // A candidate stop: its routable graph node, location, and full scoring bonus.
        struct TStop {
            uint32_t Node;
            TGeoPoint Loc;
            double Bonus;
        };

        // ---------- Stop selection -------------------------------------------------

        // Every POI worth anchoring on: reachable within the length budget AND with a
        // graph node inside the scoring radius (else visiting it earns no bonus).
        std::vector<TStop> CollectStops(const TRouteRequest& request, const TGraph& graph,
                                        const TScoringConfig& cfg, uint32_t goalNode) {
            std::vector<TStop> stops;
            for (const TPoi& poi : graph.Pois()) {
                const double detour = HaversineMeters(request.Start, poi.Location) +
                                      HaversineMeters(poi.Location, graph.NodeLocation(goalNode));
                if (detour > request.MaxLengthMeters) {
                    continue;
                }
                const auto node = graph.NearestNode(poi.Location, cfg.PoiVisitRadiusMeters);
                if (!node) {
                    continue;
                }
                stops.push_back({*node, poi.Location, poi.OverrideBonus.value_or(cfg.PoiBonus(poi))});
            }
            std::sort(stops.begin(), stops.end(),
                      [](const TStop& l, const TStop& r) { return l.Bonus > r.Bonus; });
            return stops;
        }

        // Keep the MaxCandidatePois richest stops, plus up to that many MORE chosen for
        // spatial spread (each >= spreadMeters from every already-picked one), so the
        // search isn't confined to one high-value cluster.
        std::vector<TStop> PickStops(std::vector<TStop> ranked, size_t maxCandidates,
                                     double spreadMeters) {
            std::vector<TStop> picked(ranked.begin(),
                                      ranked.begin() + std::min(ranked.size(), maxCandidates));
            size_t spreadAdded = 0;
            for (size_t i = picked.size(); i < ranked.size() && spreadAdded < maxCandidates; ++i) {
                const bool farEnough = std::none_of(
                    picked.begin(), picked.end(), [&](const TStop& s) {
                        return HaversineMeters(ranked[i].Loc, s.Loc) < spreadMeters;
                    });
                if (farEnough) {
                    picked.push_back(ranked[i]);
                    ++spreadAdded;
                }
            }
            return picked;
        }

        // ---------- Route recording (build + score + enrich) -----------------------

        // Turns an ordered stop list (or an already-built path) into a scored, enriched
        // candidate and records it. Shared by both search policies.
        class TRouteRecorder {
        public:
            TRouteRecorder(const TRouteRequest& request, const TGraph& graph,
                           const TRouteScorer& scorer, TLegRouter& router,
                           const std::vector<TStop>& stops, uint32_t startNode, uint32_t goalNode,
                           TTimeBudget& budget, TSearchResult& result)
                : Request_(request), Graph_(graph), Scorer_(scorer), Router_(router), Stops_(stops),
                  StartNode_(startNode), GoalNode_(goalNode), Budget_(budget), Result_(result) {}

            // Chain start -> stops... -> goal into one full-graph node path (empty if a
            // leg is unreachable). Used by the combination policy and by enrichment.
            std::vector<uint32_t> BuildPath(const std::vector<uint32_t>& orderedStops) {
                std::vector<uint32_t> seq{StartNode_};
                seq.insert(seq.end(), orderedStops.begin(), orderedStops.end());
                seq.push_back(GoalNode_);
                BuildPathUsed_.EnsureSize(Router_.ChainCount());
                BuildPathUsed_.Clear();  // O(1); reuse the flag array across BuildPath calls
                TUsedChains& used = BuildPathUsed_;
                std::vector<uint32_t> path{StartNode_};
                for (size_t i = 0; i + 1 < seq.size(); ++i) {
                    if (seq[i] == seq[i + 1]) {
                        continue;  // degenerate leg
                    }
                    const TLeg leg = Router_.Route(Router_.Local(seq[i]), Router_.Local(seq[i + 1]), used);
                    if (!leg.Found) {
                        return {};
                    }
                    AppendLeg(path, leg, used);
                }
                return path;
            }

            // Append a leg's fresh nodes (skipping its first, already present) and mark
            // the chains it walked as used.
            static void AppendLeg(std::vector<uint32_t>& path, const TLeg& leg, TUsedChains& used) {
                path.insert(path.end(), leg.FullNodes.begin() + 1, leg.FullNodes.end());
                for (uint32_t id : leg.ChainIds) {
                    used.Insert(id);
                }
            }

            // Score a built path from scratch; if it fits the length window, enrich + record.
            void Record(std::vector<uint32_t> fullPath, const std::vector<uint32_t>& orderedStops) {
                if (fullPath.size() < 2) {
                    return;
                }
                ++Result_.NodesExplored;
                TScoredRoute scored = Scorer_.Score(fullPath);
                Finish(std::move(fullPath), orderedStops, std::move(scored));
            }

            // Same, but with a precomputed score (from the incremental scorer).
            void RecordScored(std::vector<uint32_t> fullPath, const std::vector<uint32_t>& orderedStops,
                              TScoredRoute scored) {
                if (fullPath.size() < 2) {
                    return;
                }
                ++Result_.NodesExplored;
                Finish(std::move(fullPath), orderedStops, std::move(scored));
            }

            void Finish(std::vector<uint32_t> fullPath, const std::vector<uint32_t>& orderedStops,
                        TScoredRoute scored) {
                if (scored.LengthMeters < Request_.MinLengthMeters ||
                    scored.LengthMeters > Request_.MaxLengthMeters) {
                    return;
                }
                std::vector<uint32_t> path;
                TScoredRoute finalScored;
                {
                    TScopedStageTimer enrichTimer(StageProfile().EnrichNs);
                    std::tie(path, finalScored) =
                        Enrich(orderedStops, std::move(fullPath), std::move(scored));
                }
                Result_.Candidates.push_back(
                    {std::move(path), std::move(finalScored), Budget_.Elapsed().count()});
            }

            // Convenience: build an ordering from scratch, then record it.
            void Evaluate(const std::vector<uint32_t>& orderedStops) {
                Record(BuildPath(orderedStops), orderedStops);
            }

        private:
            // Shortest distance (m) from a point to a node-path polyline.
            double DistToPath(const TGeoPoint& p, const std::vector<uint32_t>& path) const {
                double best = std::numeric_limits<double>::infinity();
                for (size_t i = 0; i + 1 < path.size(); ++i) {
                    best = std::min(best, PointToSegmentMeters(p, Graph_.NodeLocation(path[i]),
                                                              Graph_.NodeLocation(path[i + 1])));
                    if (best <= kEnrichRadiusM) {
                        break;
                    }
                }
                return best;
            }

            // Stops we did NOT anchor on but that lie within the enrich radius of the
            // route and are worth visiting, richest first.
            std::vector<const TStop*> ExtrasNear(const std::vector<uint32_t>& orderedStops,
                                                 const std::vector<uint32_t>& path) const {
                std::unordered_set<uint32_t> used(orderedStops.begin(), orderedStops.end());
                std::vector<const TStop*> extras;
                for (const TStop& s : Stops_) {
                    if (s.Bonus > 0.0 && used.count(s.Node) == 0 &&
                        DistToPath(s.Loc, path) <= kEnrichRadiusM) {
                        extras.push_back(&s);
                    }
                }
                std::sort(extras.begin(), extras.end(),
                          [](const TStop* a, const TStop* b) { return a->Bonus > b->Bonus; });
                return extras;
            }

            // Free (penalty-free) shortest-distance length, in metres, of the stop sequence
            // start -> orderedStops... -> goal. Since free distance <= any real leg, this is
            // a true lower bound on the route's actual length.
            double StopSeqFreeMeters(const std::vector<uint32_t>& orderedStops) const {
                uint32_t prev = Router_.Local(StartNode_);
                double sum = 0.0;
                for (uint32_t node : orderedStops) {
                    const uint32_t cur = Router_.Local(node);
                    sum += Router_.FreeMeters(prev, cur);
                    prev = cur;
                }
                return sum + Router_.FreeMeters(prev, Router_.Local(GoalNode_));
            }

            // Try inserting `extra` at every gap of `orderedStops`; if some position
            // improves the score within the length cap, apply it. Returns true if so.
            bool InsertExtra(const TStop* extra, std::vector<uint32_t>& orderedStops,
                             std::vector<uint32_t>& path, TScoredRoute& scored) {
                // Length lower bound of the current route by free anchor distances, so a
                // position can be skipped the moment its minimum possible length overruns the
                // cap — that trial would be rejected after a full BuildPath+Score anyway, so
                // skipping it is bit-identical and avoids the expensive re-route+re-score.
                const double curFreeSum = StopSeqFreeMeters(orderedStops);
                const uint32_t exLocal = Router_.Local(extra->Node);

                std::vector<uint32_t> bestStops, bestPath;
                TScoredRoute bestScored = scored;
                bool improved = false;
                for (size_t pos = 0; pos <= orderedStops.size(); ++pos) {
                    // Gap (a, b) that `extra` would split; free-distance length of the trial =
                    // current minus the a->b leg plus a->extra and extra->b.
                    const uint32_t aLocal =
                        Router_.Local(pos == 0 ? StartNode_ : orderedStops[pos - 1]);
                    const uint32_t bLocal =
                        Router_.Local(pos == orderedStops.size() ? GoalNode_ : orderedStops[pos]);
                    const double trialFreeMeters = curFreeSum - Router_.FreeMeters(aLocal, bLocal) +
                                                   Router_.FreeMeters(aLocal, exLocal) +
                                                   Router_.FreeMeters(exLocal, bLocal);
                    if (trialFreeMeters > Request_.MaxLengthMeters) {
                        continue;  // can't fit even with free legs
                    }
                    std::vector<uint32_t> trial = orderedStops;
                    trial.insert(trial.begin() + static_cast<long>(pos), extra->Node);
                    std::vector<uint32_t> p = BuildPath(trial);
                    if (p.size() < 2) {
                        continue;
                    }
                    ++Result_.NodesExplored;
                    TScoredRoute sc = Scorer_.Score(p);
                    if (sc.LengthMeters <= Request_.MaxLengthMeters && sc.Score > bestScored.Score) {
                        bestScored = std::move(sc);
                        bestPath = std::move(p);
                        bestStops = std::move(trial);
                        improved = true;
                    }
                }
                if (improved) {
                    orderedStops = std::move(bestStops);
                    path = std::move(bestPath);
                    scored = std::move(bestScored);
                }
                return improved;
            }

            // Greedily fold nearby POIs into a valid route, keeping each only if it
            // raises the score and still fits the length cap.
            std::pair<std::vector<uint32_t>, TScoredRoute> Enrich(std::vector<uint32_t> orderedStops,
                                                                  std::vector<uint32_t> path,
                                                                  TScoredRoute scored) {
                for (const TStop* extra : ExtrasNear(orderedStops, path)) {
                    if (Budget_.Expired()) {
                        break;
                    }
                    InsertExtra(extra, orderedStops, path, scored);
                }
                return {std::move(path), std::move(scored)};
            }

            static constexpr double kEnrichRadiusM = 100.0;
            const TRouteRequest& Request_;
            const TGraph& Graph_;
            const TRouteScorer& Scorer_;
            TLegRouter& Router_;
            const std::vector<TStop>& Stops_;
            uint32_t StartNode_;
            uint32_t GoalNode_;
            TTimeBudget& Budget_;
            TSearchResult& Result_;
            TUsedChains BuildPathUsed_;  // reused flag array for BuildPath (O(1) Clear per call)
        };

        // ---------- Candidate ordering heuristics (EXPERIMENT) ---------------------
        //
        // The order DFS children (candidate stops) are tried in. It NEVER changes which
        // routes a completing search finds (it enumerates the whole set -> same dedup);
        // it only changes WHICH routes surface first, so it matters for (a) how soon the
        // eventual winner is found and (b) the quality/diversity of a budget-capped
        // search. AntiCluster is the DEFAULT — it found winners faster than plain bonus
        // AND lifted the dense-urban capped set (Châtelet +4.1%); the other modes are
        // kept for A/B (each was measured strictly worse on one axis). Overridden via
        // MOSES_ORDER (e.g. =bonus to roll back).
        enum class EOrderMode {
            Bonus,       // highest POI bonus first (Stops is bonus-sorted) — winners early
            Spread,      // max angular spread from the richest stop — diverse under a cap
            RootSpread,  // spread for the FIRST stop only, bonus deeper — diversity + greedy
            Density,     // bonus / free-metres detour from current — value per added length
            Sector,      // angular sectors round-robin, bonus within each — directions + value
            AntiCluster, // bonus boosted by angular distance from the prefix's OWN stops (default)
            CheapFirst,  // free-leg-doesn't-retrace (no A* needed) first, then AntiCluster key
        };

        EOrderMode ParseOrderMode(const char* s) {
            const std::string v = (s == nullptr) ? "" : s;
            if (v == "bonus" || v == "0") return EOrderMode::Bonus;
            if (v == "spread") return EOrderMode::Spread;
            if (v == "rootspread") return EOrderMode::RootSpread;
            if (v == "density") return EOrderMode::Density;
            if (v == "sector") return EOrderMode::Sector;
            if (v == "cheapfirst") return EOrderMode::CheapFirst;
            return EOrderMode::AntiCluster;  // default (unset/empty/"anticluster"/unknown)
        }

        // Planar bearing of `p` as seen from `start`, longitude compressed by cos(lat).
        double Bearing(const TGeoPoint& start, const TGeoPoint& p) {
            const double cosLat = std::cos(start.Lat * std::numbers::pi / 180.0);
            return std::atan2(p.Lat - start.Lat, (p.Lon - start.Lon) * cosLat);
        }

        // Shortest distance between two bearings on the circle, in [0, pi].
        double CircAngDist(double a, double b) {
            const double d = std::fabs(a - b);
            return d > std::numbers::pi ? 2.0 * std::numbers::pi - d : d;
        }

        // Farthest-point order on the circle of bearings: seed with the richest stop
        // (Stops is bonus-desc), then repeatedly append the stop whose bearing is most
        // distant from every stop already chosen. Fans the early children across compass.
        std::vector<size_t> SpreadPerm(const std::vector<TStop>& stops, const TGeoPoint& start) {
            const size_t n = stops.size();
            std::vector<size_t> order;
            if (n == 0) {
                return order;
            }
            std::vector<double> ang(n);
            for (size_t i = 0; i < n; ++i) {
                ang[i] = Bearing(start, stops[i].Loc);
            }
            const auto circDist = [](double a, double b) {
                const double d = std::fabs(a - b);
                return d > std::numbers::pi ? 2.0 * std::numbers::pi - d : d;
            };
            std::vector<char> used(n, 0);
            order.push_back(0);
            used[0] = 1;
            while (order.size() < n) {
                size_t best = 0;
                double bestMin = -1.0;
                for (size_t i = 0; i < n; ++i) {
                    if (used[i]) {
                        continue;
                    }
                    double m = std::numeric_limits<double>::infinity();
                    for (size_t j : order) {
                        m = std::min(m, circDist(ang[i], ang[j]));
                    }
                    if (m > bestMin) {
                        bestMin = m;
                        best = i;
                    }
                }
                order.push_back(best);
                used[best] = 1;
            }
            return order;
        }

        // Bucket stops into `sectors` angular wedges, then round-robin one stop from each
        // (bonus order preserved within a wedge, since Stops is bonus-desc). Interleaves
        // directions while keeping the highest-bonus stop of each direction near the front.
        std::vector<size_t> SectorPerm(const std::vector<TStop>& stops, const TGeoPoint& start,
                                       size_t sectors = 8) {
            const size_t n = stops.size();
            std::vector<std::vector<size_t>> buckets(sectors);
            for (size_t i = 0; i < n; ++i) {
                const double t = (Bearing(start, stops[i].Loc) + std::numbers::pi) /
                                 (2.0 * std::numbers::pi);  // [0, 1)
                const size_t s = std::min(sectors - 1, static_cast<size_t>(t * sectors));
                buckets[s].push_back(i);  // Stops is bonus-desc -> bucket stays bonus-desc
            }
            std::vector<size_t> order;
            std::vector<size_t> idx(sectors, 0);
            while (order.size() < n) {
                for (size_t s = 0; s < sectors; ++s) {
                    if (idx[s] < buckets[s].size()) {
                        order.push_back(buckets[s][idx[s]++]);
                    }
                }
            }
            return order;
        }

        // ---------- Search policies ------------------------------------------------

        // Inputs every policy needs.
        struct TSearchInputs {
            const std::vector<TStop>& Stops;
            size_t MaxStops;
            double MaxLength;
            uint64_t BudgetCheckEvery;
            TGeoPoint StartLoc;
            TGeoPoint GoalLoc;
            uint32_t StartNode;
            uint32_t GoalNode;
            TLegRouter& Router;
            TRouteRecorder& Recorder;
            TTimeBudget& Budget;
            TIncrementalScorer* IncScorer;  // null -> score from scratch at each Close
            EOrderMode Order;               // DFS child ordering heuristic (experiment)
        };

        // Advance `comb` (k ascending indices from [0, n)) to the next combination.
        // Generating C(n, k) directly avoids scanning 2^n bitmasks (no 31-bit cap).
        bool NextCombination(std::vector<size_t>& comb, size_t n, size_t k) {
            if (k == 0) {
                return false;
            }
            for (size_t i = k; i-- > 0;) {
                if (comb[i] != i + n - k) {
                    ++comb[i];
                    for (size_t j = i + 1; j < k; ++j) {
                        comb[j] = comb[j - 1] + 1;
                    }
                    return true;
                }
            }
            return false;
        }

        // Fallback policy: enumerate every subset (<= MaxStops) and every ordering,
        // each built from scratch. Kept as the simple, obviously-correct baseline.
        class TCombinationPolicy {
        public:
            explicit TCombinationPolicy(const TSearchInputs& in) : In_(in) {}

            void Run() {
                const size_t n = In_.Stops.size();
                const size_t maxK = std::min(In_.MaxStops, n);
                for (size_t k = 0; k <= maxK && !Stop_; ++k) {
                    std::vector<size_t> comb(k);
                    for (size_t i = 0; i < k; ++i) {
                        comb[i] = i;
                    }
                    do {
                        Permute(comb);
                    } while (!Stop_ && NextCombination(comb, n, k));
                }
            }

        private:
            void Permute(const std::vector<size_t>& comb) {
                std::vector<size_t> order(comb.size());
                for (size_t i = 0; i < order.size(); ++i) {
                    order[i] = i;
                }
                do {
                    if (++Tried_ % In_.BudgetCheckEvery == 0 && In_.Budget.Expired()) {
                        Stop_ = true;
                        return;
                    }
                    if (StraightLineFits(comb, order)) {
                        std::vector<uint32_t> ordered;
                        for (size_t idx : order) {
                            ordered.push_back(In_.Stops[comb[idx]].Node);
                        }
                        In_.Recorder.Evaluate(ordered);
                    }
                } while (std::next_permutation(order.begin(), order.end()));
            }

            bool StraightLineFits(const std::vector<size_t>& comb, const std::vector<size_t>& order) const {
                double s = 0.0;
                TGeoPoint prev = In_.StartLoc;
                for (size_t idx : order) {
                    s += HaversineMeters(prev, In_.Stops[comb[idx]].Loc);
                    prev = In_.Stops[comb[idx]].Loc;
                }
                return s + HaversineMeters(prev, In_.GoalLoc) <= In_.MaxLength;
            }

            const TSearchInputs& In_;
            uint64_t Tried_ = 0;
            bool Stop_ = false;
        };

        // Default policy: recursive DFS over orderings. The recursion CARRIES the
        // route-so-far (path, used chains) on its stack, so a shared prefix is built
        // exactly once — no memoisation table, minimal memory. Children are tried in
        // bonus order (Stops is bonus-sorted), so good routes surface early under a
        // tight budget.
        //
        // Pruning is by the FREE (penalty-free) shortest *physical* distance between
        // anchors: `partialMeters` is the summed free distance along the prefix's stops,
        // a true lower bound on the route built so far. A prefix is abandoned, with its
        // whole subtree, once even the straightest remaining run to the goal would
        // overrun the length quota — because routing only adds length from here on.
        class TPrefixDfsPolicy {
        public:
            explicit TPrefixDfsPolicy(const TSearchInputs& in)
                : In_(in), GoalLocal_(in.Router.Local(in.GoalNode)), UsedStop_(in.Stops.size(), 0) {
                if (In_.Order == EOrderMode::Spread || In_.Order == EOrderMode::RootSpread) {
                    Perm_ = SpreadPerm(In_.Stops, In_.StartLoc);
                } else if (In_.Order == EOrderMode::Sector) {
                    Perm_ = SectorPerm(In_.Stops, In_.StartLoc);
                } else if (In_.Order == EOrderMode::AntiCluster ||
                           In_.Order == EOrderMode::CheapFirst) {
                    Ang_.resize(In_.Stops.size());
                    for (size_t i = 0; i < In_.Stops.size(); ++i) {
                        Ang_[i] = Bearing(In_.StartLoc, In_.Stops[i].Loc);
                    }
                }
                Used_.EnsureSize(In_.Router.ChainCount());
            }

            void Run() {
                Path_ = {In_.StartNode};
                Used_.Clear();  // Gen >= 1 so untouched chains read as "not used"
                if (In_.IncScorer) {
                    In_.IncScorer->Reset();
                }
                Dfs(In_.Router.Local(In_.StartNode), 0.0, 0);
            }

        private:
            void Dfs(uint32_t lastLocal, double partialMeters, size_t depth) {
                if (In_.Budget.Expired()) {
                    return;
                }
                Close(lastLocal, partialMeters);
                if (depth >= In_.MaxStops) {
                    return;
                }
                ForEachChild(lastLocal, partialMeters, depth);
            }

            // Try every unused candidate stop as the next prefix step, in the order the
            // active heuristic prescribes. Order changes only which routes surface first
            // (a completing search enumerates them all either way).
            void ForEachChild(uint32_t lastLocal, double partialMeters, size_t depth) {
                const auto tryStop = [&](size_t si) {
                    if (!UsedStop_[si]) {
                        Extend(si, lastLocal, partialMeters, depth);
                    }
                };
                switch (In_.Order) {
                    case EOrderMode::Bonus:
                        for (size_t si = 0; si < In_.Stops.size(); ++si) {
                            tryStop(si);
                        }
                        return;
                    case EOrderMode::Spread:
                    case EOrderMode::Sector:
                        for (size_t si : Perm_) {
                            tryStop(si);
                        }
                        return;
                    case EOrderMode::RootSpread:
                        if (depth == 0) {
                            for (size_t si : Perm_) {
                                tryStop(si);
                            }
                        } else {
                            for (size_t si = 0; si < In_.Stops.size(); ++si) {
                                tryStop(si);
                            }
                        }
                        return;
                    case EOrderMode::Density: {
                        // bonus per free-metre of detour from the current position: reach
                        // the most value for the least added length first.
                        std::vector<std::pair<double, size_t>> ord;
                        for (size_t si = 0; si < In_.Stops.size(); ++si) {
                            if (UsedStop_[si]) {
                                continue;
                            }
                            const uint32_t sLocal = In_.Router.Local(In_.Stops[si].Node);
                            const double m = sLocal == lastLocal
                                                 ? 1.0
                                                 : std::max(1.0, In_.Router.FreeMeters(lastLocal, sLocal));
                            ord.push_back({In_.Stops[si].Bonus / m, si});
                        }
                        std::sort(ord.begin(), ord.end(),
                                  [](const auto& a, const auto& b) { return a.first > b.first; });
                        for (const auto& [key, si] : ord) {
                            Extend(si, lastLocal, partialMeters, depth);
                        }
                        return;
                    }
                    case EOrderMode::AntiCluster: {
                        // bonus-greedy, but each candidate's bonus is boosted (up to 2x) by
                        // how far its bearing is from the stops ALREADY in this prefix. At
                        // depth 0 the prefix is empty -> pure bonus (winner found early);
                        // deeper, it pushes each route to spread its own stops -> diverse
                        // routes for a budget-capped search, without abandoning bonus.
                        std::vector<std::pair<double, size_t>> ord;
                        {
                            TScopedStageTimer t(StageProfile().OrderingNs);
                            for (size_t si = 0; si < In_.Stops.size(); ++si) {
                                if (UsedStop_[si]) {
                                    continue;
                                }
                                double mind = std::numbers::pi;  // empty prefix -> max spread
                                for (size_t sj = 0; sj < In_.Stops.size(); ++sj) {
                                    if (UsedStop_[sj]) {
                                        mind = std::min(mind, CircAngDist(Ang_[si], Ang_[sj]));
                                    }
                                }
                                const double key =
                                    In_.Stops[si].Bonus * (1.0 + mind / std::numbers::pi);
                                ord.push_back({key, si});
                            }
                            std::sort(ord.begin(), ord.end(),
                                      [](const auto& a, const auto& b) { return a.first > b.first; });
                        }
                        for (const auto& [key, si] : ord) {
                            Extend(si, lastLocal, partialMeters, depth);
                        }
                        return;
                    }
                    case EOrderMode::CheapFirst: {
                        // Try children whose precomputed free leg avoids every already-used
                        // chain FIRST (Route() returns it with NO penalised A*, the dominant
                        // cost), tie-broken by the AntiCluster key; the children that would
                        // need A* come after. NB: on a COMPLETING search this changes only the
                        // order, not the total A* count (each (prefix,child) leg is routed once
                        // regardless) — it's aimed at budget-capped queries / earlier winners.
                        std::vector<std::tuple<int, double, size_t>> ord;  // (needsAStar, -key, si)
                        {
                            TScopedStageTimer t(StageProfile().OrderingNs);
                            for (size_t si = 0; si < In_.Stops.size(); ++si) {
                                if (UsedStop_[si]) {
                                    continue;
                                }
                                double mind = std::numbers::pi;
                                for (size_t sj = 0; sj < In_.Stops.size(); ++sj) {
                                    if (UsedStop_[sj]) {
                                        mind = std::min(mind, CircAngDist(Ang_[si], Ang_[sj]));
                                    }
                                }
                                const double key =
                                    In_.Stops[si].Bonus * (1.0 + mind / std::numbers::pi);
                                const uint32_t sLocal = In_.Router.Local(In_.Stops[si].Node);
                                const int needsAStar =
                                    (sLocal != lastLocal &&
                                     TLegRouter::Retraces(In_.Router.FreeLeg(lastLocal, sLocal), Used_))
                                        ? 1
                                        : 0;
                                ord.push_back({needsAStar, key, si});
                            }
                            std::sort(ord.begin(), ord.end(), [](const auto& a, const auto& b) {
                                if (std::get<0>(a) != std::get<0>(b)) {
                                    return std::get<0>(a) < std::get<0>(b);  // no-A* group first
                                }
                                return std::get<1>(a) > std::get<1>(b);  // then higher AntiCluster key
                            });
                        }
                        for (const auto& [needsAStar, key, si] : ord) {
                            Extend(si, lastLocal, partialMeters, depth);
                        }
                        return;
                    }
                }
            }

            // Close the current prefix into a full route start -> prefix... -> goal.
            void Close(uint32_t lastLocal, double partialMeters) {
                if (partialMeters + In_.Router.FreeMeters(lastLocal, GoalLocal_) > In_.MaxLength) {
                    return;  // even the shortest way back overruns the length quota
                }
                if (lastLocal == GoalLocal_) {  // degenerate closing leg (e.g. empty loop)
                    if (In_.IncScorer) {
                        In_.Recorder.RecordScored(Path_, OrderedStops_, [&] {
                            TScopedStageTimer t(StageProfile().IncScoreNs);
                            return In_.IncScorer->ScoreClose(Path_, {});
                        }());
                    } else {
                        In_.Recorder.Record(Path_, OrderedStops_);
                    }
                    return;
                }
                const TLeg leg = In_.Router.Route(lastLocal, GoalLocal_, Used_);
                if (!leg.Found) {
                    return;
                }
                std::vector<uint32_t> full = Path_;
                full.insert(full.end(), leg.FullNodes.begin() + 1, leg.FullNodes.end());
                if (In_.IncScorer) {
                    TScoredRoute scored = [&] {
                        TScopedStageTimer t(StageProfile().IncScoreNs);
                        return In_.IncScorer->ScoreClose(full, leg.FullNodes);
                    }();
                    In_.Recorder.RecordScored(std::move(full), OrderedStops_, std::move(scored));
                } else {
                    In_.Recorder.Record(std::move(full), OrderedStops_);
                }
            }

            // Add stop `si` to the prefix (push state, recurse, pop state).
            void Extend(size_t si, uint32_t lastLocal, double partialMeters, size_t depth) {
                const TStop& s = In_.Stops[si];
                const uint32_t sLocal = In_.Router.Local(s.Node);
                const double childMeters = partialMeters + In_.Router.FreeMeters(lastLocal, sLocal);
                if (childMeters + In_.Router.FreeMeters(sLocal, GoalLocal_) > In_.MaxLength) {
                    return;  // this stop (and anything past it) can't close within length
                }
                const size_t pathMark = Path_.size();
                std::vector<uint32_t> added;
                bool pushedLeg = false;
                if (sLocal != lastLocal) {
                    const TLeg leg = In_.Router.Route(lastLocal, sLocal, Used_);
                    if (!leg.Found) {
                        return;
                    }
                    Path_.insert(Path_.end(), leg.FullNodes.begin() + 1, leg.FullNodes.end());
                    if (In_.IncScorer) {
                        TScopedStageTimer t(StageProfile().IncScoreNs);
                        In_.IncScorer->PushLeg(leg.FullNodes);
                        pushedLeg = true;
                    }
                    for (uint32_t id : leg.ChainIds) {
                        if (Used_.Insert(id)) {
                            added.push_back(id);  // newly introduced -> remove on backtrack
                        }
                    }
                }
                UsedStop_[si] = 1;
                OrderedStops_.push_back(s.Node);
                Dfs(sLocal, childMeters, depth + 1);
                OrderedStops_.pop_back();
                UsedStop_[si] = 0;
                Path_.resize(pathMark);
                if (pushedLeg) {
                    TScopedStageTimer t(StageProfile().IncScoreNs);
                    In_.IncScorer->PopLeg();
                }
                for (uint32_t id : added) {
                    Used_.Erase(id);
                }
            }

            const TSearchInputs& In_;
            uint32_t GoalLocal_;                 // contracted-graph id of the goal anchor
            std::vector<uint32_t> Path_;         // start -> prefix... (full node ids)
            TUsedChains Used_;                   // chains walked by the prefix
            std::vector<uint32_t> OrderedStops_;  // prefix stop nodes, in order
            std::vector<char> UsedStop_;         // which stops are in the prefix
            std::vector<size_t> Perm_;           // precomputed child order (Spread/Sector/RootSpread)
            std::vector<double> Ang_;            // per-stop bearing from start (AntiCluster)
        };
    } // namespace

    TSearchResult TPoiCombinationFinder::Find(const TRouteRequest& request, const TGraph& graph,
                                              const TRouteScorer& scorer, TTimeBudget& budget) {
        TSearchResult result;

        // Snap endpoints to routable nodes sharing a connected component.
        const TGraph::TEndpointSnap snap = graph.SnapEndpoints(request.Start, request.End, 2000.0);
        if (!snap.Connected) {
            return result;
        }
        const uint32_t startNode = *snap.StartNode;
        const uint32_t goalNode = *snap.GoalNode;
        const TScoringConfig& cfg = scorer.GetConfig();

        // Choose the candidate stops, then build the leg router over {start, goal,
        // stops} — it contracts the graph and precomputes the free legs once.
        const std::vector<TStop> stops = PickStops(CollectStops(request, graph, cfg, goalNode),
                                                   Params.MaxCandidatePois, cfg.SolverCandidateSpreadMeters);

        std::vector<uint32_t> anchors{startNode, goalNode};
        for (const TStop& s : stops) {
            anchors.push_back(s.Node);
        }
        StageProfile().Reset();  // per-search stage breakdown (DFS A*/ordering/scoring/enrich)
        const auto precomputeStart = std::chrono::steady_clock::now();
        TLegRouter router(graph, cfg, anchors, cfg.RevisitEdgePenalty);
        result.PrecomputeMicros = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - precomputeStart)
                .count());
        result.ContractedNodes = router.ContractedNodes();
        result.ContractedEdges = router.ContractedEdges();
        result.DijkstraMicros = router.DijkstraMicros();

        TRouteRecorder recorder(request, graph, scorer, router, stops, startNode, goalNode, budget,
                                result);

        // The prefix DFS scores incrementally: a leg is scored once as the prefix grows
        // and rolled back on backtrack, instead of re-scoring the whole route at every
        // Close. Bit-identical to scoring from scratch (verified across IdF stations);
        // ~15-40% faster on completing searches.
        std::unique_ptr<TIncrementalScorer> incScorer;
        if (Params.Policy == ESearchPolicy::PrefixDfs) {
            incScorer = std::make_unique<TIncrementalScorer>(graph, cfg, scorer.GetExtraPlaces());
        }

        // DFS child-ordering heuristic. Default anticluster (best across the IdF station
        // suite); override via MOSES_ORDER=bonus|spread|rootspread|density|sector.
        const EOrderMode orderMode = ParseOrderMode(std::getenv("MOSES_ORDER"));

        const TSearchInputs inputs{stops,
                                   Params.MaxStops,
                                   request.MaxLengthMeters,
                                   Params.BudgetCheckEvery,
                                   request.Start,
                                   graph.NodeLocation(goalNode),
                                   startNode,
                                   goalNode,
                                   router,
                                   recorder,
                                   budget,
                                   incScorer.get(),
                                   orderMode};

        if (Params.Policy == ESearchPolicy::Combination) {
            TCombinationPolicy(inputs).Run();
        } else {
            TPrefixDfsPolicy(inputs).Run();
        }
        result.AStarCalls = router.AStarCalls();
        const TStageProfile& prof = StageProfile();
        result.LegRouteMicros = prof.LegRouteNs / 1000;
        result.AStarMicros = prof.AStarNs / 1000;
        result.OrderingMicros = prof.OrderingNs / 1000;
        result.IncScoreMicros = prof.IncScoreNs / 1000;
        result.EnrichMicros = prof.EnrichNs / 1000;
        result.AStarSearchMicros = prof.AStarSearchNs / 1000;
        result.AStarReconMicros = prof.AStarReconNs / 1000;
        result.AStarExpansions = prof.AStarExpansions;
        result.AStarRelaxations = prof.AStarRelaxations;
        return result;
    }
} // namespace NMoses
