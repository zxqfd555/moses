// Central place for the knobs you are most likely to tweak.

// API base URL. Empty string means "same origin" — which works both in dev
// (Vite proxies /api to the backend) and in production (backend serves the app).
export const API_BASE = "";

// Default length window shown in the form, in kilometers (spec: 7–21 km).
export const DEFAULT_MIN_KM = 7;
export const DEFAULT_MAX_KM = 21;

// How many routes to ask for by default (the backend caps this).
export const DEFAULT_MAX_ROUTES = 5;

// Debug mode. This starter build keeps it on so you can see route scores, how
// many routes were explored, and choose the solver + its time limit. Flip to
// false (or gate on a URL flag) once you are happy with the results.
export const DEBUG = true;

// Solvers exposed in the debug panel. Keep in sync with the backend factory.
export const SOLVERS = [
  { id: "branch_and_bound", label: "Branch & bound (walk search)" },
  { id: "poi_combination", label: "POI combination" },
];

export const DEFAULT_SOLVER = "branch_and_bound";
export const DEFAULT_MAX_SOLVE_SECONDS = 30;
