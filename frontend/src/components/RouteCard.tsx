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

// Drinking fountains are conveniences, not sights: they belong in the amenities
// section, never in the attractions list (and never as a Wikipedia link).
const AMENITY_POI_KIND = "drinkingWater";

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

// Aggregate amenities by category into emoji-prefixed counts: "🚰 3 Water
// Fountains · 🚻 1 Toilet · 🧺 2 Picnic Tables".
function summariseAmenities(points: Poi[]): string[] {
  const counts = new Map<string, { emoji: string; label: string; n: number }>();
  for (const p of points) {
    const label = categoryLabel(p);
    const entry = counts.get(label) ?? { emoji: poiEmoji(p), label, n: 0 };
    entry.n += 1;
    counts.set(label, entry);
  }
  return [...counts.values()]
    .sort((a, b) => b.n - a.n)
    .map(({ emoji, label, n }) => `${emoji} ${n} ${n === 1 ? label : pluralise(label)}`);
}

function pluralise(label: string): string {
  return /s$/i.test(label) ? label : label + "s";
}

export default function RouteCard({ token, index, route }: RouteCardProps) {
  const km = (route.lengthMeters / 1000).toFixed(1);
  const gain = Math.round(route.elevationGainMeters);
  const loss = Math.round(route.elevationLossMeters);

  // "What you'll see" splits in two. The top half is the sights: scored POIs
  // (fountains excluded — they are amenities). Those with a real Wikipedia
  // article are shown individually as links; the rest are grouped into counts.
  const attractions = route.pois.filter((p) => p.kind !== AMENITY_POI_KIND);
  const notable = attractions.filter((p) => p.wikipediaUrl);
  const rest = attractions.filter((p) => !p.wikipediaUrl);
  const summary = summarise(rest);
  // The bottom half is the conveniences: aggregated amenity counts.
  const amenitySummary = summariseAmenities(route.amenities ?? []);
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
          {attractions.length > 0 && <span className="stat">★ {attractions.length} POIs</span>}
          {DEBUG && <span className="stat debug-score">score {Math.round(route.score)}</span>}
          {DEBUG && route.foundAtMs !== undefined && (
            <span className="stat debug-score">found @ {(route.foundAtMs / 1000).toFixed(2)}s</span>
          )}
        </div>

        {/* What you'll see along the way: sights up top, conveniences below. */}
        {(notable.length > 0 || summary.length > 0 || forestPct > 0 || amenitySummary.length > 0) && (
          <div className="route-details">
            {/* Sights: Wikipedia links, then grouped counts of the rest. */}
            {(notable.length > 0 || summary.length > 0) && (
              <div className="route-attractions">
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
              </div>
            )}
            {forestPct > 0 && (
              <div className="forest-line">🌲 {forestPct.toFixed(1)}% through forest</div>
            )}
            {/* Conveniences: aggregated amenity counts. */}
            {amenitySummary.length > 0 && (
              <div className="route-amenities">{amenitySummary.join(" · ")}</div>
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
