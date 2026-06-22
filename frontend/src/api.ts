// Thin wrappers around the backend HTTP API. Every network call lives here so
// you have one place to look when wiring things up or debugging.

import { API_BASE } from "./config";
import type {
  ClientConfig,
  DownloadCheck,
  JobStatus,
  Route,
  SearchRequest,
  SearchStats,
  Suggestion,
} from "./types";

// A network/HTTP failure the UI can render with a friendly, reassuring message
// (see friendlyError). `kind` tells timeouts apart from server errors so we can
// word them differently.
export class ApiError extends Error {
  kind: "timeout" | "network" | "server" | "notfound";
  status?: number;
  constructor(kind: ApiError["kind"], message: string, status?: number) {
    super(message);
    this.name = "ApiError";
    this.kind = kind;
    this.status = status;
  }
}

// Turn any thrown error into a calm, human "we're already fixing it" message.
export function friendlyError(e: unknown): { title: string; body: string } {
  const kind = e instanceof ApiError ? e.kind : "network";
  switch (kind) {
    case "timeout":
      return {
        title: "This is taking longer than usual",
        body: "The server didn't respond in time. Something seems sluggish — we're already looking into it. Try again in a minute.",
      };
    case "notfound":
      return {
        title: "We couldn't find this page",
        body: "The link is stale or the result has already been removed. Start a new search.",
      };
    case "server":
      return {
        title: "Something broke",
        body: "An error happened on our side — we're already fixing it. Please try again a little later.",
      };
    default:
      return {
        title: "Can't reach the server",
        body: "We couldn't reach the service. Check your connection — and we'll fix our side in the meantime.",
      };
  }
}

// fetch() with a hard timeout (AbortController) that maps every failure mode to
// an ApiError, so callers/pages get a consistent, friendly error to show.
async function fetchJson(url: string, init?: RequestInit, timeoutMs = 15000): Promise<Response> {
  const controller = new AbortController();
  const timer = window.setTimeout(() => controller.abort(), timeoutMs);
  let res: Response;
  try {
    res = await fetch(url, { ...init, signal: controller.signal });
  } catch (e) {
    if (e instanceof DOMException && e.name === "AbortError") {
      throw new ApiError("timeout", "request timed out");
    }
    throw new ApiError("network", "network error");
  } finally {
    window.clearTimeout(timer);
  }
  if (!res.ok) {
    if (res.status === 404) throw new ApiError("notfound", "not found", 404);
    throw new ApiError("server", `HTTP ${res.status}`, res.status);
  }
  return res;
}

// Runtime client config (maintenance flag). Failure is non-fatal — assume the
// site is open rather than locking everyone out on a hiccup.
export async function getConfig(): Promise<ClientConfig> {
  try {
    const res = await fetchJson(`${API_BASE}/api/config`, undefined, 6000);
    return res.json();
  } catch {
    return { maintenance: false };
  }
}

// Aggregate search statistics for the hidden /stats dashboard.
export async function getStats(): Promise<SearchStats> {
  const res = await fetchJson(`${API_BASE}/api/stats`, undefined, 15000);
  return res.json();
}

// Autocomplete suggestions for a typed query.
export async function geocode(query: string, lang = "en"): Promise<Suggestion[]> {
  const url = `${API_BASE}/api/geocode?q=${encodeURIComponent(query)}&lang=${lang}`;
  try {
    const res = await fetchJson(url, undefined, 8000);
    return res.json();
  } catch {
    return [];
  }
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
  const res = await fetchJson(`${API_BASE}/api/search`, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(req),
  });
  const data = await res.json();
  return data.token as string;
}

// Poll the status/result of a search.
export async function pollSearch(token: string): Promise<JobStatus> {
  const res = await fetchJson(`${API_BASE}/api/search/${token}`, undefined, 12000);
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
