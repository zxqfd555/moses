// Thin wrappers around the backend HTTP API. Every network call lives here so
// you have one place to look when wiring things up or debugging.

import { API_BASE } from "./config";
import type { DownloadCheck, JobStatus, Route, SearchRequest, Suggestion } from "./types";

// Autocomplete suggestions for a typed query.
export async function geocode(query: string, lang = "en"): Promise<Suggestion[]> {
  const url = `${API_BASE}/api/geocode?q=${encodeURIComponent(query)}&lang=${lang}`;
  const res = await fetch(url);
  if (!res.ok) return [];
  return res.json();
}

// Ask whether this search would trigger a one-time regional map download. Purely
// informational (no side effects), so the UI can confirm with the user first.
export async function checkDownload(req: SearchRequest): Promise<DownloadCheck> {
  const res = await fetch(`${API_BASE}/api/search/check`, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(req),
  });
  if (!res.ok) {
    // On any failure, assume nothing to download rather than blocking the search.
    return { needsDownload: false, regions: [], approxSizeMb: 0 };
  }
  return res.json();
}

// Kick off a search; returns the polling token.
export async function startSearch(req: SearchRequest): Promise<string> {
  const res = await fetch(`${API_BASE}/api/search`, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(req),
  });
  if (!res.ok) {
    const text = await res.text();
    throw new Error(`search failed: ${text}`);
  }
  const data = await res.json();
  return data.token as string;
}

// Poll the status/result of a search.
export async function pollSearch(token: string): Promise<JobStatus> {
  const res = await fetch(`${API_BASE}/api/search/${token}`);
  if (!res.ok) throw new Error("could not fetch search status");
  return res.json();
}

// Download URL for a route's GPX file.
export function gpxUrl(token: string, index: number): string {
  return `${API_BASE}/api/route/${token}/${index}.gpx`;
}

// Best-effort "Open in Google Maps" link. Google can't render our exact path, so
// we send the start, end, and a few sampled waypoints and let it route between
// them — handy as a rough preview, but the GPX file is the source of truth.
export function googleMapsUrl(route: Route): string {
  const pts = route.polyline;
  if (pts.length < 2) return "https://www.google.com/maps";
  const origin = pts[0];
  const destination = pts[pts.length - 1];

  // Sample up to 8 intermediate waypoints (Google's free limit is ~9).
  const maxWaypoints = 8;
  const inner = pts.slice(1, -1);
  const step = Math.max(1, Math.floor(inner.length / maxWaypoints));
  const waypoints: string[] = [];
  for (let i = 0; i < inner.length && waypoints.length < maxWaypoints; i += step) {
    waypoints.push(`${inner[i][0]},${inner[i][1]}`);
  }

  const params = new URLSearchParams({
    api: "1",
    origin: `${origin[0]},${origin[1]}`,
    destination: `${destination[0]},${destination[1]}`,
    travelmode: "walking",
  });
  if (waypoints.length > 0) params.set("waypoints", waypoints.join("|"));
  return `https://www.google.com/maps/dir/?${params.toString()}`;
}
