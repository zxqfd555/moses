// One route in the results list: a non-interactive map preview, summary stats,
// and actions (open full map, download GPX, open in Google Maps).

import { Link } from "react-router-dom";

import RouteMap from "./RouteMap";
import { googleMapsUrl, gpxUrl } from "../api";
import { DEBUG } from "../config";
import { categoryLabel, poiEmoji, poiTitle } from "../poiIcons";
import type { Poi, Route } from "../types";

interface RouteCardProps {
  token: string;
  index: number;
  route: Route;
}

// Group non-Wikipedia points by category into "2 Sculptures, 5 Water Fountains".
function summarise(points: Poi[]): string[] {
  const counts = new Map<string, number>();
  for (const p of points) {
    const label = categoryLabel(p);
    counts.set(label, (counts.get(label) ?? 0) + 1);
  }
  // Most numerous first.
  return [...counts.entries()]
    .sort((a, b) => b[1] - a[1])
    .map(([label, n]) => `${n} ${n === 1 ? label : pluralise(label)}`);
}

function pluralise(label: string): string {
  return /s$/i.test(label) ? label : label + "s";
}

export default function RouteCard({ token, index, route }: RouteCardProps) {
  const km = (route.lengthMeters / 1000).toFixed(1);
  const gain = Math.round(route.elevationGainMeters);
  const loss = Math.round(route.elevationLossMeters);

  // "What you'll see" details. Points with a real Wikipedia article are shown
  // individually as Wikipedia links; the rest are grouped into category counts.
  const allPoints: Poi[] = [...route.pois, ...(route.amenities ?? [])];
  const notable = allPoints.filter((p) => p.wikipediaUrl);
  const rest = allPoints.filter((p) => !p.wikipediaUrl);
  const summary = summarise(rest);
  const forestPct =
    route.forestMeters && route.lengthMeters > 0
      ? (route.forestMeters / route.lengthMeters) * 100
      : 0;

  return (
    <div className="route-card">
      {/* The preview links to the full interactive page. */}
      <Link to={`/route/${token}/${index}`} className="route-preview">
        <RouteMap polyline={route.polyline} pois={route.pois} interactive={false} height="180px" />
      </Link>

      <div className="route-body">
        <div className="route-stats">
          <span className="stat">
            <strong>{km}</strong> km
          </span>
          <span className="stat">▲ {gain} m</span>
          <span className="stat">▼ {loss} m</span>
          {route.pois.length > 0 && <span className="stat">★ {route.pois.length} POIs</span>}
          {DEBUG && <span className="stat debug-score">score {Math.round(route.score)}</span>}
        </div>

        {/* What you'll see along the way. */}
        {(notable.length > 0 || summary.length > 0 || forestPct > 0) && (
          <div className="route-details">
            {notable.length > 0 && (
              <ul className="notable-list">
                {notable.map((p, i) => (
                  <li key={i}>
                    {poiEmoji(p)}{" "}
                    {/* Links here are Wikipedia-only by construction. */}
                    <a href={p.wikipediaUrl} target="_blank" rel="noreferrer">
                      {poiTitle(p)}
                    </a>
                  </li>
                ))}
              </ul>
            )}
            {summary.length > 0 && <div className="summary-line">{summary.join(" · ")}</div>}
            {forestPct > 0 && (
              <div className="forest-line">🌲 {forestPct.toFixed(1)}% through forest</div>
            )}
          </div>
        )}

        <div className="route-actions">
          <Link className="action" to={`/route/${token}/${index}`}>
            Open map
          </Link>
          <a className="action" href={gpxUrl(token, index)}>
            Download GPX
          </a>
          <a className="action" href={googleMapsUrl(route)} target="_blank" rel="noreferrer">
            Google Maps
          </a>
        </div>
      </div>
    </div>
  );
}
