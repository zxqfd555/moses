// Types shared across the app. They mirror the backend JSON shapes.

// A coordinate is serialised by the backend as a compact [lat, lon] array.
export type LatLon = [number, number];

// One geocoder suggestion (from /api/geocode).
export interface Suggestion {
  label: string; // full one-line text, used in the input box once picked
  name: string; // primary line (the place's own name)
  context: string; // secondary line (city / region / country)
  category: string; // friendly type, e.g. "Town", "Train station"
  lat: number;
  lon: number;
}

// A point of interest a route visits.
export interface Poi {
  location: LatLon;
  kind: string;
  name: string;
  subtype?: string; // specific OSM value, e.g. "monument", "viewpoint"
  description?: string; // free-text blurb from the OSM `description` tag
  link?: string; // optional "learn more" URL (website / wikipedia / wikidata)
  wikipediaUrl?: string; // set only when there is a real Wikipedia article
  onWikipedia?: boolean; // true iff wikipediaUrl is set
  photoUrl?: string; // direct image URL (OSM image / wikimedia_commons), shown in the popup
  isHeritage?: boolean; // listed heritage monument (OSM `heritage` tag)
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
  foundAtMs?: number; // debug: ms into the solve when this route was found
  pois: Poi[];
  amenities?: Poi[]; // convenience stops (water, toilets, picnic tables)
}

// Possible job states while polling /api/search/{token}.
export type JobState =
  | "pending"
  | "downloading"
  | "preparing"
  | "solving"
  | "done"
  | "error";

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
  // One-time region download progress (present while state === "downloading").
  downloadRegion?: string;
  downloadBytes?: number;
  downloadTotalBytes?: number;
}

// The search parameters the form collects.
export interface SearchRequest {
  start: LatLon;
  end?: LatLon;
  minLengthMeters: number;
  maxLengthMeters: number;
  maxRoutes: number;
  maxSolveSeconds: number;
}

// Reply from /api/search/check: whether a one-time map download is needed first.
export interface DownloadCheck {
  needsDownload: boolean;
  regions: { name: string; approxSizeMb: number }[];
  approxSizeMb: number;
}

// Runtime client config from /api/config.
export interface ClientConfig {
  maintenance: boolean; // when true, the home page is closed with a "stay tuned" notice
}

// One rolling bucket of aggregate counts (today / week / all-time).
export interface StatsBucket {
  searches: number;
  avgSolveMs: number;
  avgRoutes: number;
}

// Aggregate search statistics from /api/stats (powers the hidden dashboard).
export interface SearchStats {
  today: StatsBucket;
  week: StatsBucket;
  allTime: StatsBucket;
  topStarts: { lat: number; lon: number; count: number }[];
}
