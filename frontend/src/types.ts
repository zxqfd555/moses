// Types shared across the app. They mirror the backend JSON shapes.

// A coordinate is serialised by the backend as a compact [lat, lon] array.
export type LatLon = [number, number];

// One geocoder suggestion (from /api/geocode).
export interface Suggestion {
  label: string;
  type: string;
  lat: number;
  lon: number;
}

// A point of interest a route visits.
export interface Poi {
  location: LatLon;
  kind: string;
  name: string;
  subtype?: string; // specific OSM value, e.g. "monument", "viewpoint"
  link?: string; // optional "learn more" URL (website / wikipedia / wikidata)
  wikipediaUrl?: string; // set only when there is a real Wikipedia article
  onWikipedia?: boolean; // true iff wikipediaUrl is set
  bonus?: number;
}

// A route returned by the backend.
export interface Route {
  polyline: LatLon[];
  lengthMeters: number;
  forestMeters?: number; // length running through forest/wood
  elevationGainMeters: number;
  elevationLossMeters: number;
  score: number;
  pois: Poi[];
  amenities?: Poi[]; // convenience stops (water, toilets, picnic tables)
}

// Possible job states while polling /api/search/{token}.
export type JobState = "pending" | "preparing" | "solving" | "done" | "error";

// The full job document the backend stores and we poll.
export interface JobStatus {
  state: JobState;
  routes?: Route[];
  nodesExplored?: number;
  solveMs?: number;
  message?: string;
  error?: string;
  tilesTotal?: number;
  tilesDone?: number;
}

// The search parameters the form collects.
export interface SearchRequest {
  start: LatLon;
  end?: LatLon;
  minLengthMeters: number;
  maxLengthMeters: number;
  maxRoutes: number;
  solver: string;
  maxSolveSeconds: number;
}
