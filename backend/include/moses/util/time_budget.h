#pragma once

#include <chrono>

namespace NMoses {
    // A wall-clock countdown used by the solvers to bound their run time.
    //
    // IMPORTANT: the clock starts when the budget is constructed. We deliberately
    // create it AFTER the map data is downloaded and the graph is built, so the
    // download time is never charged against the solver (per the product spec).
    class TTimeBudget {
    public:
        explicit TTimeBudget(std::chrono::milliseconds limit)
            : Limit(limit)
            , Start(std::chrono::steady_clock::now())
        {
        }

        // Convenience constructor from seconds.
        static TTimeBudget FromSeconds(double seconds) {
            return TTimeBudget(std::chrono::milliseconds(static_cast<int64_t>(seconds * 1000.0)));
        }

        std::chrono::milliseconds Elapsed() const {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - Start);
        }

        bool Expired() const {
            return Elapsed() >= Limit;
        }

        std::chrono::milliseconds Remaining() const {
            const auto elapsed = Elapsed();
            return elapsed >= Limit ? std::chrono::milliseconds(0) : Limit - elapsed;
        }

    private:
        std::chrono::milliseconds Limit;
        std::chrono::steady_clock::time_point Start;
    };
} // namespace NMoses
