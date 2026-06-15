# moses — weekend hike route generator

**Hiker** (codename *moses*) builds the most *interesting* walking route from a
start point — a **loop** if you give one point, or **A → B** if you give two.
"Interesting" is a configurable score that rewards forest trails, viewpoints,
castles, waterside paths, parks and more. Targeted at the Paris / Île-de-France
region; map data comes from OpenStreetMap.

```
moses/
  backend/    C++23 solver + HTTP API (Conan, CMake, gtest)
  frontend/   React + Vite + TypeScript single-page app (Leaflet maps)
```

## Quick start

**Backend** (serves the API on :8080):

```bash
cd backend
make test     # build + run the test suite under sanitizers
make build    # build the release server binary
make run      # run it
```

**Frontend**:

```bash
cd frontend
npm install
npm run dev   # http://localhost:5173 (proxies /api to the backend on :8080)
```

Open http://localhost:5173, type a start point (e.g. "Saint-Rémy-lès-Chevreuse"),
optionally an end point, and search.

## How it works

1. The frontend POSTs a search; the backend returns a **token** and works
   asynchronously. The frontend polls `/api/search/{token}` once a second.
2. A worker computes the region the search needs (a circle for loops, an ellipse
   for A→B), downloads only the missing **OSM tiles** from Overpass into
   `maps_cache/` (cached and reused; the solver clock starts *after* downloads),
   and builds a routing graph.
3. A **solver** (`IPathFinder`) explores routes under a time budget, scoring each
   with the weights in `backend/config/scoring.json`.
4. Up to 5 **distinct** routes (each ≥40% different from the others) are returned,
   best score first, each with a Leaflet preview, stats, GPX download, and a
   best-effort "Open in Google Maps" link.

See `backend/` and `frontend/` for module-level detail. Scoring weights are all in
`backend/config/scoring.json` — edit freely; the backend reloads them per search.

## Notes / things to calibrate

- The **"other interesting" POI bonus** defaults to 500 in `scoring.json` — tune by hand.
- **Elevation** is best-effort (a public DEM API queried for final routes only).
- **Google Maps** can't draw an arbitrary off-road path, so that link is a rough
  preview; the exact route lives in the in-app map and the GPX file.
- First search in a new area is slow (Overpass downloads, with rate-limit
  backoff); repeat searches reuse the `maps_cache/` shards and are fast.
