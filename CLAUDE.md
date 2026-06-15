# CLAUDE.md — moses (Hiker)

Context for resuming work. Read this first.

## What this is

**Hiker** (codename *moses*) generates the most *interesting* weekend walking route
from a start point — a **loop** if one point is given, or **A→B** if two. "Interesting"
is a configurable score favouring forest trails, viewpoints, castles, churches,
waterside paths, parks, etc. Target region: **Paris / Île-de-France**. Map data: OSM.

- `backend/` — C++23 solver + HTTP API (Conan, CMake, gtest).
- `frontend/` — React + Vite + TypeScript SPA (Leaflet maps).

## Build / run / test

**Backend** (`cd backend`):
- `make build` → release `moses_server`
- `make run` → build + run (API on :8080)
- `make test` → Debug + sanitizers (ASan/UBSan/LSan) + ctest. **83 tests, all passing.**
- `make debug` / `make clean`

**Frontend** (`cd frontend`):
- `npm install` then `npm run dev` → http://localhost:5173 (Vite proxies `/api` → :8080)
- `npm run build` → type-check (`tsc -b`) + bundle to `dist/`
- Backend can serve `dist/` via `MOSES_STATIC_DIR`.

**Server env vars** (all optional): `MOSES_HOST` (0.0.0.0), `MOSES_PORT` (8080),
`MOSES_DB` (moses.sqlite), `MOSES_CACHE_DIR` (maps_cache), `MOSES_CONFIG`
(config/scoring.json), `MOSES_STATIC_DIR` (none), `MOSES_THREADS` (2),
`MOSES_TILE_SOURCE` (`pbf` default | `overpass`), `MOSES_OVERPASS_ENDPOINT`.

## Toolchain (important)

- Built with **GCC 12** (`g++-12`, install: `sudo apt install g++-12`). The Makefile
  selects it via `GXX` (default 12; `make GXX=14 ...` once a newer one exists) and
  pins Conan to the same compiler (`-s compiler.version`, `compiler_executables`).
  Switching `GXX` needs a `make clean` (deps rebuild for the new ABI).
- libstdc++-12 has the C++23 library we need (`std::expected`, etc.); only
  `std::print` requires GCC 14, so we don't use it yet.
- Language nuance (NOT a compiler bug — still true on GCC 12): a default argument
  can't value-init a *nested* aggregate that has default member initializers. So
  solver/downloader tunables (`TBranchAndBoundParams`, `TPoiCombinationParams`,
  `TOverpassRetryPolicy`) live at **namespace scope**, which lets each class keep a
  single canonical `explicit T(Params p = {})` constructor.
- Deps via **Conan** (`conanfile.txt`): gtest, spdlog, cpp-httplib, nlohmann_json,
  sqlite3, libcurl, protozero, zlib.
- **libosmium** is header-only and NOT on Conan; CMake fetches it at configure time
  (`FetchContent`, tag v2.20.0). Needs network on first configure.

## Code conventions (mirror ../proust)

Namespace `NMoses`; type prefixes `T`/`I`/`E`; PascalCase members & methods; spdlog
logging; comments in English. Headers in `include/moses/<module>/`, impl in
`src/<module>/`; everything compiles into static lib `moses_lib`, linked by
`moses_server` and `tests`. CMake globs sources (CONFIGURE_DEPENDS) — new `.cpp`/
`test_*.cpp` are picked up automatically.

## Backend module map (`include/moses/`, `src/`)

- **util/** — `geo` (haversine, tile/circle/ellipse math), `time_budget`,
  `http_client` (`IHttpClient` + curl impl; tests inject a fake), `proximity` (grid).
- **formats/** — proxy types: `geo`(TGeoPoint), `way`(EWayKind, TWayAttributes incl.
  AlongWater/InPark/InForest), `poi`(EPoiKind, TPoi), `route`, `route_request`, `json`
  (ADL to/from_json; TGeoPoint serialises as `[lat,lon]`).
- **graph/** — `graph` (TGraph CSR + spatial grid + POIs + amenities; TGraphBuilder),
  `osm_parser` (classify ways/POIs/amenities, build graph, **castle accessibility
  filter**, forest/park rings), `tile_source` (`ITileSource` interface),
  `overpass` (per-tile Overpass downloader, retry/backoff), `pbf_tile_source`
  (regional .osm.pbf via libosmium → tiles), `regions` (registry), `pathfinder`
  (Dijkstra + generic A*), `elevation` (best-effort DEM).
- **algorithms/** — `scoring_config` (`TScoringConfig`, loads scoring.json),
  `scorer` (`TRouteScorer`: per-meter additive + 10 m re-walk zeroing + POI bonuses
  with spacing caps + forest meters; `FindPoisAlongPolyline`), `similarity`
  (dedup, ≥40% different), `path_finder` (`IPathFinder` + factory),
  `branch_and_bound` (solver 1), `poi_combination` (solver 2, with greedy enrichment).
- **storage/** — `durable_storage` (`IDurableStorage`: SetValue/AppendValue/GetByKey/
  GetValues), `sqlite_storage` (one `kv(tbl,k,doc)` table + json_extract; mutex-guarded).
- **server/** — `gpx`, `geocode` (Photon proxy, Paris-biased, cached), `job_worker`
  (async pool), `http_server` (cpp-httplib), and `src/main.cpp` wires it all.

## Search lifecycle (job_worker.cpp)

1. `POST /api/search` → store `pending` job, return token; frontend polls
   `GET /api/search/{token}` once/second.
2. Worker: compute needed tiles (circle for loop / ellipse for A→B) → `ITileSource`
   PrepareTiles (download/extract missing) → build graph. **Solver time budget starts
   only AFTER this** (download time never counted).
3. Run chosen solver under budget → dedup distinct (≤ `maxRoutes`) → fetch elevation →
   store `done` with routes, `nodesExplored`, `solveMs`.
4. `GET /api/route/{token}/{i}.gpx` → GPX download.

## Map data: PBF tile source (default)

- One **regional .osm.pbf** (Geofabrik) downloaded once into
  `maps_cache/extracts/<region>.osm.pbf` (Île-de-France ≈ 319 MB), then a single
  libosmium pass produces only the needed tiles into `maps_cache/pbf*_X_Y.json`.
  Offline & no rate limits after the first download. **Lazy per search zone.**
- Regions in `graph/regions.cpp` (Île-de-France + neighbours, approximate bboxes —
  extend freely). A tile resolves to the region containing its centre; tiles outside
  all regions are skipped (logged).
- **Cache versioning**: tile filenames carry a version (`pbf…vN`, overpass `t…vN`).
  Because PBF tiles store raw OSM tags, changing *what we extract/score* needs **no
  re-download** — only re-parse (tags are already cached). Bump the version constant
  only if the per-tile JSON shape itself changes.
- `overpass` source still exists (`MOSES_TILE_SOURCE=overpass`) with retry/backoff;
  slower due to public rate limits.

## Scoring (config-driven)

All weights live in **`backend/config/scoring.json`** (JSONC, reloaded every search;
defaults mirrored in `TScoringConfig`). Per-meter: highway 1 / road 3 / path 6,
+1 along water, +1 park (additive). Re-walk within 10 m → ×0. POI bonuses: belvedere
500, castle 1000, attraction 600, water 150, beach 1000, church 300, other 500.
Wikipedia bonus +700 (**only a real `wikipedia` tag** — not wikidata/website);
church-on-Wikipedia = 900 flat. Spacing caps: water 3 km, beach 10 km, church 5 km.
POI visit radius 60 m.

**NOT yet in config (hardcoded — candidates to externalise):**
- Castle accessibility heuristic: kept only if ≥**3** other mapped points within
  **350 m** (`osm_parser.cpp`, `TOsmParser::Build` defaults).
- Solver 2 greedy enrichment radius **100 m** (`poi_combination.cpp`).
- Download tile size **0.05°**, region margin, budget cap, etc. (`TJobWorker::TConfig`).

## POIs vs amenities

- Scenic **POIs** (castle/viewpoint/attraction/beach/church/other) are scored.
- **Amenities** (all drinking water, toilets, picnic tables) are display-only,
  attached to finished routes (`route.amenities`), not scored.
- POIs are extracted from both nodes AND areas (ways, via centroid).
- Frontend shows emoji icons per type; route cards list Wikipedia POIs as links +
  category counts + “% through forest”.

## Known limitations / next steps

- **Route diversity**: branch_and_bound often returns few distinct routes (dedup
  collapses similar loops); main tuning area. Params exposed in
  `algorithms/branch_and_bound.h`.
- **Border hikes across regions**: each tile is produced by exactly one region by
  centre; no cross-PBF merge yet (Geofabrik extracts overlap a bit, so usually fine).
- **Elevation** is best-effort (public open-elevation; final routes only).
- **Google Maps** link is best-effort waypoints (can't draw the exact off-road path);
  the in-app Leaflet map + GPX are authoritative.
- `"other"` POI bonus (500) is a placeholder to calibrate.

## Verify quickly

`cd backend && make test` (83/83). Then `make run` + `cd frontend && npm run dev`,
open http://localhost:5173, search near "Saint-Rémy-lès-Chevreuse". First PBF search
downloads the IdF extract (~minutes once); afterwards tiles are cached and instant.
