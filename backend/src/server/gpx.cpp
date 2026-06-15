#include "moses/server/gpx.h"

#include <sstream>

namespace NMoses {
    namespace {
        // Escape the five XML special characters in a free-text name.
        std::string XmlEscape(const std::string& s) {
            std::string out;
            out.reserve(s.size());
            for (char c : s) {
                switch (c) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    case '"': out += "&quot;"; break;
                    case '\'': out += "&apos;"; break;
                    default: out += c;
                }
            }
            return out;
        }
    } // namespace

    std::string RouteToGpx(const TRoute& route, const std::string& name) {
        std::ostringstream os;
        os.precision(7);
        os << std::fixed;
        os << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        os << "<gpx version=\"1.1\" creator=\"moses\" "
              "xmlns=\"http://www.topografix.com/GPX/1/1\">\n";
        os << "  <trk>\n    <name>" << XmlEscape(name) << "</name>\n    <trkseg>\n";
        for (const TGeoPoint& p : route.Polyline) {
            os << "      <trkpt lat=\"" << p.Lat << "\" lon=\"" << p.Lon << "\"></trkpt>\n";
        }
        os << "    </trkseg>\n  </trk>\n</gpx>\n";
        return os.str();
    }
} // namespace NMoses
