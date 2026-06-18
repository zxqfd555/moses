#pragma once

#include <chrono>
#include <cstdint>

namespace NMoses {
    // Diagnostic per-search stage timers. One set per worker thread (thread_local), reset
    // at the start of a search and read into the debug doc at the end. Scoped timers
    // accumulate wall-clock ns into a named bucket; overhead is two clock reads per scope,
    // negligible against the work being timed. Buckets may nest (e.g. AStarNs is a subset
    // of LegRouteNs) — read the comments on each field for what's inside what.
    struct TStageProfile {
        uint64_t LegRouteNs = 0;  // TLegRouter::Route total (free-leg reuse + penalised A*)
        uint64_t AStarNs = 0;     // just the penalised A* inside Route (subset of LegRouteNs)
        uint64_t OrderingNs = 0;  // DFS child-ordering heuristic (key build + sort)
        uint64_t IncScoreNs = 0;  // incremental scorer push/pop/close (the prefix scoring)
        uint64_t EnrichNs = 0;    // enrichment: from-scratch re-scoring of inserted POIs
        // Within penalised A* (AStarNs = AStarSearchNs + AStarReconNs):
        uint64_t AStarSearchNs = 0;   // the A* graph search (pop/expand/relax)
        uint64_t AStarReconNs = 0;    // reconstruction (CheapestEdge + SubNodes expansion)
        uint64_t AStarExpansions = 0; // total nodes expanded across all A* calls
        uint64_t AStarRelaxations = 0;  // total out-edges examined across all A* calls
        void Reset() { *this = TStageProfile{}; }
    };

    // Shared thread_local instance (inline function => one entity across TUs, per thread).
    inline TStageProfile& StageProfile() {
        thread_local TStageProfile profile;
        return profile;
    }

    // RAII: add the wall-time of its scope to `acc` (a TStageProfile bucket).
    class TScopedStageTimer {
    public:
        explicit TScopedStageTimer(uint64_t& acc)
            : Acc_(acc), T0_(std::chrono::steady_clock::now()) {}
        ~TScopedStageTimer() {
            Acc_ += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - T0_)
                    .count());
        }
        TScopedStageTimer(const TScopedStageTimer&) = delete;
        TScopedStageTimer& operator=(const TScopedStageTimer&) = delete;

    private:
        uint64_t& Acc_;
        std::chrono::steady_clock::time_point T0_;
    };
} // namespace NMoses
