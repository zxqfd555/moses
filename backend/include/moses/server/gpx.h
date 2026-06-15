#pragma once

#include <string>

#include "moses/formats/route.h"

namespace NMoses {
    // Serialise a route's polyline as a GPX 1.1 track. This is what the
    // "Download GPX" button returns; it loads in any GPS app or watch.
    std::string RouteToGpx(const TRoute& route, const std::string& name = "Moses route");
} // namespace NMoses
