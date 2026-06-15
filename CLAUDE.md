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
  solver/downloader tunables (`TPoiCombinationParams`,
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
- **graph/** — `graph` (TGraph CSR + spatial grid + POIs + amenities + **connected
  components**; `SnapEndpoints` resolves start/end to routable, connected nodes —
  avoids isolated fragments; TGraphBuilder), `osm_parser` (classify ways/POIs/
  amenities, build graph, **castle accessibility filter**, forest/park rings),
  `tile_source` (`ITileSource` interface), `overpass` (per-tile Overpass downloader,
  retry/backoff), `pbf_tile_source` (regional .osm.pbf via libosmium → tiles),
  `regions` (`TRegionIndex`: planet-wide Geofabrik index resolver), `pathfinder`
  (Dijkstra + generic A*), `elevation` (best-effort DEM).
- **algorithms/** — `scoring_config` (`TScoringConfig`, loads scoring.json),
  `scorer` (`TRouteScorer`: per-meter additive + 10 m re-walk zeroing + POI bonuses
  with spacing caps + forest meters; `FindPoisAlongPolyline`), `similarity`
  (dedup, ≥40% different), `path_finder` (`IPathFinder` + factory),
  `poi_combination` (the only solver: picks which POIs to visit, connects them with
  attractiveness-weighted A*, then greedy enrichment). `nodesExplored` = count of
  full candidate routes built & scored (varies per query — not a fixed number).
- **storage/** — `durable_storage` (`IDurableStorage`: SetValue/AppendValue/GetByKey/
  GetValues), `sqlite_storage` (one `kv(tbl,k,doc)` table + json_extract; mutex-guarded).
- **server/** — `gpx`, `geocode` (Photon proxy, Paris-biased, cached; returns
  `{name, context, category, label, lat, lon}` per suggestion — primary line + region
  context + friendly category), `job_worker` (async pool), `http_server` (cpp-httplib),
  and `src/main.cpp` wires it all.

## Search lifecycle (job_worker.cpp)

0. (optional) `POST /api/search/check` with the request → `{needsDownload, regions,
   approxSizeMb}`. Local-only check (no network): true when a needed tile's region
   extract isn't on disk yet. The frontend uses it to confirm a one-time download.
1. `POST /api/search` → store `pending` job, return token; frontend polls
   `GET /api/search/{token}` once/second.
2. Worker: compute needed tiles (circle for loop / ellipse for A→B) → `ITileSource`
   PrepareTiles (download/extract missing) → build graph. **Solver time budget starts
   only AFTER this** (download time never counted). While a region extract downloads,
   state is `downloading` with byte-level progress (`downloadRegion/Bytes/TotalBytes`)
   via `SetDownloadProgress`; tile extraction reports under `preparing`. Endpoints are
   resolved with `TGraph::SnapEndpoints` (connectivity-aware: A→B snaps both ends into
   the connected component nearest BOTH, so the route exists; loops pick the largest
   nearby component — never an isolated fragment). Finish early with a clear message if
   a point has no node within 2 km (`startSnapped`/`endSnapped`) or if start & finish
   have no shared component (`startGoalConnected=false`).
3. Run the solver under budget → dedup distinct (≤ `maxRoutes`) → fetch elevation →
   store `done` with routes, `nodesExplored`, `solveMs`.
4. `GET /api/route/{token}/{i}.gpx` → GPX download.

Every job doc carries a **`debug`** object keyed by the token (= request ID): request
params, tiles total/outside-coverage, regionsNeeded, graph nodes/edges, start/endSnapped,
candidatesFound, nodesExplored, solveMs, created/finishedAt, outcome. So a request ID
alone is enough to diagnose a search after the fact (look it up in `moses.sqlite`,
table `kv`, `tbl='jobs'`). The results page shows the request ID in its footer.

## Map data: PBF tile source (default)

- One **regional .osm.pbf** (Geofabrik) downloaded once into
  `maps_cache/extracts/<region>.osm.pbf` (Île-de-France ≈ 319 MB), then a single
  libosmium pass produces only the needed tiles into `maps_cache/pbf*_X_Y.json`.
  Offline & no rate limits after the first download. **Lazy per search zone.**
- **Planet-wide region resolution — NO hardcoded list** (`graph/regions.cpp`,
  `TRegionIndex`). On first use we download Geofabrik's machine-readable
  `index-v1.json` (~4 MB, cached at `maps_cache/geofabrik-index-v1.json`): every
  extract on the server with its coverage polygon + pbf URL (~555 of them). Any point
  on Earth resolves to the **smallest extract whose polygon contains it** (least data
  to download), via `GetRegionIndex(http, cacheDir).RegionForPoint/RegionForTile`
  (point-in-polygon, smallest-area-first; bbox prefilter). Oceans/unmapped → nullptr.
  Cache filename / extract path uses the Geofabrik id (e.g. `rhone-alpes`,
  `ural-fed-district`, `berlin`, `kanto`). The index is shared process-wide, keyed by
  cache dir (one parse). Download size for the confirmation prompt comes from a HEAD
  (`IHttpClient::ContentLength`), not a hardcoded number.
- Tiles **outside all coverage are NOT cached** (a stale empty would shadow the area
  if coverage later changes); the cheap point-in-polygon lookup just re-runs each
  search. Download failures likewise aren't cached, so a retry can succeed.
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
POI visit radius 60 m (scoring). The solver (poi_combination) only commits to a POI
stop if a graph node is within this radius of it — so it never builds a wasteful
out-and-back to a POI it can't actually reach within scoring range. **Map icons** are
annotated separately: the finished route shows every POI within
`routePoiAnnotationRadiusMeters` (default 80 m, display only, uncapped), with duplicate
same-named POIs collapsed (`DedupNamedPois`). **Wikipedia eligibility**: the Wikipedia bonus AND the
clickable Wikipedia link only apply to kinds listed in `wikipediaEligibleKinds`
(default: all kinds except `drinkingWater`) — a fountain with a `wikipedia` tag
earns nothing extra and shows no link. Gated in `TScoringConfig::PoiBonus(TPoi)`
(bonus) and `job_worker.cpp` (link/flag stripped from ineligible route POIs).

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
- Frontend shows emoji icons per type. Route cards split "what you'll see" in two:
  the **sights** on top (Wikipedia POIs as links + category counts of the rest,
  fountains excluded) and an **amenities** summary below (aggregated counts of
  water/toilets/picnic tables), plus “% through forest”.

## Known limitations / next steps

- **Route diversity**: `poi_combination` can return few distinct routes (dedup
  collapses similar loops); main tuning area. Params in
  `algorithms/poi_combination.h` (`TPoiCombinationParams`). (The old
  `branch_and_bound` solver has been removed — `poi_combination` is the only one.)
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
