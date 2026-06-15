#pragma once

#include <optional>
#include <string>

#include "moses/util/geo.h"

namespace NMoses {
    // Default length window, in meters, when the user does not specify one
    // (7 km .. 21 km per the product spec).
    inline constexpr double DEFAULT_MIN_LENGTH_M = 7000.0;
    inline constexpr double DEFAULT_MAX_LENGTH_M = 21000.0;
    inline constexpr double DEFAULT_MAX_SOLVE_SECONDS = 30.0;
inline constexpr int DEFAULT_MAX_ROUTES = 5;

    // A solver-facing description of what the user asked for. This is the proxy
    // type between the HTTP API and the algorithms.
    struct TRouteRequest {
        TGeoPoint Start;
        // When empty the route is a loop returning to Start; otherwise it is an
        // A -> B route ending at End.
        std::optional<TGeoPoint> End;

        double MinLengthMeters = DEFAULT_MIN_LENGTH_M;
        double MaxLengthMeters = DEFAULT_MAX_LENGTH_M;

        // How many distinct routes to return (best score first).
        int MaxRoutes = DEFAULT_MAX_ROUTES;

        // Solver id. Only "poi_combination" exists; kept for forward compatibility.
        std::string Solver = "poi_combination";
        // Debug control exposed in the UI: how long the solver may run.
        double MaxSolveSeconds = DEFAULT_MAX_SOLVE_SECONDS;

        bool IsLoop() const {
            return !End.has_value();
        }
    };
} // namespace NMoses
