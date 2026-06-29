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
- `make test` → Debug + sanitizers (ASan/UBSan/LSan) + ctest. **104 tests, all passing.**
- `make debug` / `make clean`
- `make prepare-france` → **one-time map prep** for a new server: download + tile a
  region into a packed binary store (see "Deployment" below). `make prepare-france
  REGION=ile-de-france` for a single region.

**Frontend** (`cd frontend`):
- `npm install` then `npm run dev` → http://localhost:5173 (Vite proxies `/api` → :8080)
- `npm run build` → type-check (`tsc -b`) + bundle to `dist/`
- Backend can serve `dist/` via `MOSES_STATIC_DIR`.

**Server env vars** (all optional): `MOSES_HOST` (0.0.0.0), `MOSES_PORT` (8080),
`MOSES_DB` (moses.sqlite), `MOSES_CACHE_DIR` (maps_cache), `MOSES_CONFIG`
(config/scoring.json), `MOSES_STATIC_DIR` (none), `MOSES_THREADS` (2),
`MOSES_TILE_SOURCE` (`pbf` default | `overpass`), `MOSES_OVERPASS_ENDPOINT`,
`MOSES_PRUNE_DEADENDS` (1 default; 0 disables no-POI dead-end stripping).
- **`MOSES_TILE_PACK`** (default none): path PREFIX of a packed tile store
  (`<prefix>.dat` + `<prefix>.sqlite`). When set, the server reads pre-tiled binary
  tiles from the pack by seek (no download/extract/parse per search). This is the
  production deployment mode — set it to the pack built by `make prepare-france`
  (e.g. `MOSES_TILE_PACK=maps_cache/france_pack`). Unset → legacy per-tile JSON cache.
- **`MOSES_PREPARE_BATCH`** (96): tiles held in RAM per libosmium pass during prep.
  Lower (48/32) on a small-RAM box; higher is faster. Prep-only.
- **`MOSES_PREPARE_MAX_EXTRACT_MB`** (1500): skip any Geofabrik extract bigger than
  this (france-latest 4.8 GB, britain-and-ireland 6 GB, europe 33 GB) at BOTH prep and
  search — so a coastal/border/overseas tile no extract under the cap covers is left
  empty (route still builds from the land tiles) instead of triggering a multi-GB
  download + OOM. Every French région is < 600 MB. 0 = unlimited.
- **`MOSES_MAX_STOPS`** (4): max POIs ("anchor points") visited per route. 3 is
  ~1.3% worse routes on average but 1.5–4.8× faster on completing searches (A/B knob).

**Route regression harness** (`tools/route_regression.py`): runs a fixed set of
IdF station loops (Saint-Rémy, Gif-sur-Yvette, Rambouillet, Bourg-la-Reine, Châtelet,
7–21 km) against a RUNNING server and compares routes to a saved baseline — so an
optimisation can be checked to not worsen routes WITHOUT a rebuild. `--record` on a
known-good build to set `tools/route_regression_baseline.json`, then run with no args
to check (exit 1 if any query degraded). Completing queries must stay bit-identical;
budget-capped ones (dense urban) are compared by score and never hard-fail. Re-record
on purpose whenever scoring changes (routes are then expected to move).

## Deployment: preparing the map on a new server

The map is NOT in the repo — each server builds its own offline tile pack once.

1. Install the toolchain (see "Toolchain" below): `g++-12`, cmake, conan, ninja.
2. `cd backend && make prepare-france` (or `tools/prepare-france.sh`). This builds the
   server, downloads the needed Geofabrik `.osm.pbf` extracts once
   (`maps_cache/extracts/`, ~6 GB), and tiles them into a **packed binary store**
   `maps_cache/france_pack.{dat,sqlite}` (~5.6 GB, **2 inodes**). Pre-classified binary
   tiles (no JSON) — a search reads them by `pread` with no download/extract/parse.
   - One-time, safe to re-run (already-tiled tiles are skipped → resumes if interrupted).
   - Knobs: `make prepare-france REGION=ile-de-france` for one region;
     `MOSES_PREPARE_BATCH=48 make prepare-france` on a small-RAM box (the script
     documents resources: ~6 GB net, ~12 GB disk incl. extracts, ~3-7 GB RAM/pass,
     minutes-to-hours). Giant parent extracts are skipped automatically (the cap), so
     coastal/border tiles are simply absent — routes still build from land tiles.
3. Run the server pointed at the pack:
   `MOSES_TILE_PACK=maps_cache/france_pack ./build/Release/moses_server`
   (set the same `MOSES_TILE_PACK` in whatever service/systemd unit runs it).
4. The `maps_cache/extracts/*.pbf` can be deleted after prep to reclaim disk (the pack
   is self-contained); a future re-prep would re-download them.

Refreshing the map (newer OSM data): delete the pack + extracts and re-run step 2.
Changing what's *extracted/classified* in code bumps `PBF_TILE_VERSION`
(`pbf_tile_source.cpp`) → the old pack is ignored and a re-prep is needed (binary tiles
store classified results, not raw tags, so a re-parse alone no longer suffices).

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
**Three layers, separated on purpose** (OSM utilities | pure graph algorithms we
optimise hard | the route solver): `graph/` ← `algorithms/` ← `solver/`.

- **graph/** — OSM-derived data + building. `graph` (TGraph CSR + spatial grid + POIs +
  amenities + **connected components**; `SnapEndpoints` resolves start/end to routable,
  connected nodes — avoids isolated fragments; TGraphBuilder. `Build(grid, pruneDeadEnds)`
  can strip **no-POI dead-end tails** (`PruneNoPoiDeadEnds`): iterated leaf-removal of
  degree-1 nodes that aren't within 80 m of a scored POI, cascading back to the first real
  junction. Connectivity-safe by construction and POI-preserving, so good routes never
  change. On IdF station loops this cut the full graph ~7–14% and the contracted graph
  ~25% with **bit-identical** routes. On by default; off via `MOSES_PRUNE_DEADENDS=0`),
  `osm_parser` (classify ways/POIs/amenities, build graph, **POI accessibility filter**
  via the POI factory, forest/park rings), `poi_factory` (`IPoi` polymorphic POIs +
  `CreatePoi` factory; most kinds use the default always-accessible impl, castles/
  fortresses (`TCastlePoi`) override `IsAccessible` — see castle accessibility below),
  `tile_source` (`ITileSource` interface), `overpass` (per-tile Overpass downloader,
  retry/backoff), `pbf_tile_source` (regional .osm.pbf via libosmium → tiles), `regions`
  (`TRegionIndex`: planet-wide Geofabrik index resolver), `elevation` (best-effort DEM).
- **algorithms/** — pure, heavily-optimised graph algorithms (no OSM/solver deps). `dijkstra`
  (generic `Dijkstra(TDijkstraContext)`) and `astar` (generic `AStar(TAStarContext)`) —
  each in its own header, **templated on the graph type** (so they run on full or contracted
  graph) AND on the cost/heuristic functors (call-site lambdas inlined into the hot loop —
  why they're header-only, no `.cpp`); contexts hold graph/functors/buffers **entirely by
  reference, no pointers**. Both share one open-set: `indexed_heap` (`TIndexedMinHeap`, a
  hand-rolled binary min-heap with O(1) decrease-key via a node→slot map and generation-
  stamped O(1) reset) — replaces a `std::priority_queue` with lazy deletion, so the heap
  holds one slot per node and never pops a stale entry; ties broken by node id for a
  deterministic pop order (routes stay bit-identical). Validated against `bellman_ford`
  (`BellmanFord`, a heap-free O(V·E) reference used ONLY in tests) by `test_shortest_paths_stress`:
  5000 random graphs each cross-checking Dijkstra vs BF (directed, random weights) and A* vs
  BF (undirected, integer coords, **L1/Manhattan** edge weight & heuristic — admissible and
  consistent, unlike squared-Euclidean which breaks the triangle inequality). `pathfinder` is
  a thin `TGraph` umbrella (`ShortestDistancesFrom`/`ShortestPath` over those contexts).
- **solver/** (was `algorithms/`) — the route solver. `scoring_config` (`TScoringConfig`,
  loads scoring.json), `scorer` (`TRouteScorer`: per-meter additive + 10 m re-walk zeroing +
  POI bonuses with spacing caps + forest meters; `FindPoisAlongPolyline`), `incremental_scorer`
  (`TIncrementalScorer`: push/pop leg-by-leg scoring for the prefix DFS, bit-identical to
  `TRouteScorer`), `similarity` (dedup, ≥40% different), `path_finder` (`IPathFinder` +
  factory), `leg_router` (`TLegRouter`: routes attractiveness-weighted legs between anchors
  on the contracted graph), `poi_combination` (the only solver: picks which POIs to visit,
  connects them via `TLegRouter`, then greedy enrichment; **search policy** swappable, see
  below). Plus `contracted_graph` (`TContractedGraph`: the full graph with every degree-2
  "shape point" chain collapsed into one atomic edge — same shortest paths, far fewer nodes
  for A* to expand; keeps anchors (start/goal/stops); `CostFirst`/`CostAgain` + dense
  `ChainId` filled per search, `LengthMeters` for the length prune; `SubNodes` expands a
  found edge back to full ids). It lives here, not in `algorithms/`, because it depends on
  `scoring_config`. `nodesExplored` = full candidate routes built & scored; `aStarCalls` =
  legs that needed a penalised A* (the rest reused a precomputed free leg).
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

> **Production = the packed binary store** (`MOSES_TILE_PACK`, built by
> `make prepare-france`; see "Deployment" above). The per-tile JSON cache below is the
> legacy / dev path used when no pack is set (and by tests/overpass). The pack stores
> the SAME tiles but pre-classified in a flat binary (`TOsmParser::SerializeState`),
> read via `pread` — no JSON parse or tag re-classification at search time (was ~67% of
> request→response on dense cities). `TTilePack` (`graph/tile_pack.*`): one `.dat` +
> one `.sqlite` index `(x,y,ver)→(off,len)`, ~2 inodes for all of France.

- One **regional .osm.pbf** (Geofabrik) downloaded once into
  `maps_cache/extracts/<region>.osm.pbf` (Île-de-France ≈ 319 MB), then libosmium
  produces only the needed tiles into `maps_cache/pbf*_X_Y.json`.
  Offline & no rate limits after the first download. **Lazy per search zone.**
  **Two-pass read** (`pbf_tile_source.cpp`): besides raw nodes/ways, a
  `MultipolygonManager` assembles **forest/park multipolygon RELATIONS** (big woods
  with clearings — e.g. Forêt de Sénart — are relations, not closed ways) and emits
  their outer rings as synthetic "way" polygons into the same tiles, so paths inside
  them get `InForest`/`InPark` too. Complements the raw-way path (skips `from_way`
  areas). This is what makes a Chevreuse-valley loop read ~40–50% forest instead of
  a few %. Closed-way forests still flow through the normal way handler.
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
defaults mirrored in `TScoringConfig`). Per-meter: highway 1 / road 3 / path 5,
+1 along water, **+2 park OR +2 forest** (the two are mutually exclusive — a forest is
not also counted as a park — and equal; set so in `TOsmParser::Build`). The solver's A*
uses per-meter as a *speed* (edge cost = length / score), so `MaxPerMeterScore` must
stay an upper bound (path + water + max(park,forest)) or the heuristic overestimates.
Re-walk within 10 m → ×0 (final-**score** zeroing).
**Revisit penalty** (`revisitEdgePenalty`, default 10): while the solver *routes* a
multi-leg trip, an edge already walked earlier on the SAME route costs 10× more to
traverse again — so the way back takes fresh ground instead of retracing the way out
(no boring out-and-back loops). It steers, doesn't forbid (a sole bridge still works);
A* stays admissible since penalties only raise costs. This is routing-time, distinct
from `rewalkScoreMultiplier` (which is about the final score). Because legs now depend
on which edges earlier legs used, the per-pair leg cache is gone (`poi_combination`). POI bonuses: belvedere
500, castle 1000 (base), attraction 600, water 150, beach 1000, church 650, other 500.
**Castle/manor diversity**: a castle's base is `1000 + castleCategoryBonus·NearbyCategories
+ castlePointBonus·NearbyPoints` (defaults 50/category, 10/point) — the surroundings
counts are measured at build time within `castleAccessRadiusM` and stamped on the POI
(`TPoi::NearbyCategories/NearbyPoints`). So a castle in a rich, varied cluster outscores
an isolated one (this is what gets e.g. Château de la Madeleine, no `wikipedia` tag,
into routes). `historic=manor` classifies as a castle too.
**Subtype overrides** (`poiSubtype` in scoring.json → `SubtypeBonus`): when a POI's
OSM subtype matches, it REPLACES the kind bonus — e.g. artwork 200, memorial 200
(both kind Other). **Add-ons** stacked on the base bonus: a photo (`image` or
`wikimedia_commons` → `TPoi::PhotoUrl`) = +50 (`photoBonus`); a listed heritage
monument (`heritage` tag → `TPoi::IsHeritage`) = +150 (`heritageBonus`). The photo
also renders in the route's map popup (the hint behind the emoji). The solver scores
anchors with the full `PoiBonus(TPoi)` so these affect routing, not just display.
Wikipedia bonus +150 (**only a real `wikipedia` tag** — not wikidata/website; stacks
on the base, no church special-case anymore). Spacing caps: water 3 km, beach 10 km, church 5 km.
POI visit radius 60 m (scoring). The solver (poi_combination) only commits to a POI
stop if a graph node is within this radius of it — so it never builds a wasteful
out-and-back to a POI it can't actually reach within scoring range. **Scoring is the
hot path** (the solver scores hundreds of candidate routes per search); `TRouteScorer`
builds a one-time **POI spatial grid** (`PoiCells`, cell ~ visit radius) so `ScorePois`
tests only POIs near the route, not all of them — gathered as a conservative superset
(cells along the polyline plus a neighbour ring sized to the radius, exact distance still
checked), in original index order so the score is bit-identical to a full scan.
Projection hoists its `cos` to one value per polyline vertex. This cut a Saint-Rémy
search ~4.8× (≈6.8 s → ≈1.4 s), bit-identical. **Map icons** are
annotated separately: the finished route shows every POI within
`routePoiAnnotationRadiusMeters` (default 80 m, display only, uncapped), with duplicate
same-named POIs collapsed (`DedupNamedPois`). **Wikipedia eligibility**: the Wikipedia bonus AND the
clickable Wikipedia link only apply to kinds listed in `wikipediaEligibleKinds`
(default: all kinds except `drinkingWater`) — a fountain with a `wikipedia` tag
earns nothing extra and shows no link. Gated in `TScoringConfig::PoiBonus(TPoi)`
(bonus) and `job_worker.cpp` (link/flag stripped from ineligible route POIs).

**Castle/manor accessibility** (decided in `TOsmParser::Build` from surroundings, the
visitor-access flag comes from `TCastlePoi::HasVisitorAccess`). A castle is kept iff
it documents **visitor access** (`opening_hours`/`opening_hours:visitors`/`fee`, any
value) **OR** its surroundings within `castleAccessRadiusM` (350 m) are rich enough:
≥`castleMinCategories` (5) distinct point categories, OR ≥`castleMinCategoriesWithToilets`
(3) categories **plus toilets**, OR ≥`castleMinPoints` (15) points. The same
surroundings counts feed the diversity bonus above. A lone château in the fields is
dropped; a hilltop park castle like la Madeleine (no hours, no `wikipedia`, but 8
categories around it) is kept. Category = `PoiCategory(TPoi)` (kind, or subtype for
Other/amenities), de-duplicated by (category, location).

`historic=castle` / non-empty `castle_type` AND `historic=fort`/`fortress`/`city_gate`/
`manor` all classify as `Castle`.

**NOT yet in config (hardcoded — candidates to externalise):**
- Solver 2 greedy enrichment radius **100 m** (`poi_combination.cpp`).
- Download tile size **0.05°**, region margin, budget cap, etc. (`TJobWorker::TConfig`).

## Solver internals: contraction, leg routing, search policies

The solver (`poi_combination`) is decomposed into small classes so each step is
readable in isolation. The pipeline of one search:

1. **Stop selection** (`CollectStops` + `PickStops`) — every POI reachable within the
   length budget with a graph node in scoring radius, ranked by bonus; keep the richest
   `MaxCandidatePois` plus that many more chosen for spatial spread
   (`solverCandidateSpreadMeters`).
2. **Leg router** (`TLegRouter`, `algorithms/leg_router.*`) — built once over the
   anchors {start, goal, stops}. It **contracts** the graph (degree-2 chains collapsed,
   anchors kept), fills per-search costs, then runs **one Dijkstra per anchor**:
   - the cost tree gives the **free** (penalty-free) attractiveness-optimal leg to every
     other anchor — so most legs cost **no A* at all** (precomputed & reused);
   - its distance array is the **exact admissible+consistent heuristic** for any A*
     aimed at that anchor;
   - a second length-only Dijkstra fills the **anchor↔anchor metre matrix** (`FreeMeters`).
   `Route(from,to,used)` returns the free leg when it avoids every already-used chain;
   only when the free path would **retrace** a used chain does it run a penalised A*
   (revisit cost `CostAgain = CostFirst × revisitEdgePenalty`). That A* count is
   `aStarCalls`.
3. **Search policy** (`ESearchPolicy` in `poi_combination.h`) — *swappable, easy to roll
   back*. Both explore the **same** orderings, so results are bit-identical; they differ
   only in efficiency:
   - `PrefixDfs` (**default**): recursive DFS that carries (path, used chains, ordered
     stops, `partialMeters`) on the call stack — a shared prefix's legs are built **once**
     (no memo table). Children tried in the order set by the **ordering heuristic** below.
   - `Combination` (fallback): every subset × every ordering, each built from scratch.

   **Child-ordering heuristic** (`EOrderMode` in `poi_combination.cpp`, `MOSES_ORDER`
   env). The order DFS children (candidate stops) are tried in NEVER changes which routes
   a *completing* search returns (it enumerates the whole set → same dedup, bit-identical);
   it only changes WHICH routes surface first — so it sets (a) how soon the winner is found
   and (b) the quality/diversity of a *budget-capped* search (e.g. dense-urban Châtelet at
   the 60 s cap). Default **`anticluster`**: bonus-greedy at depth 0 (first stop = richest
   POI → winner found early) but at deeper depths each candidate's bonus is scaled ×(1..2)
   by its bearing distance from the stops ALREADY in *that* route — so each route spreads
   its own geometry → a diverse capped set without abandoning bonus. It beat plain bonus on
   BOTH axes (winners found sooner AND Châtelet capped set `+4.1%`, uniformly higher at
   every rank). Alternatives kept for A/B, each measured strictly worse on one axis:
   `bonus` (winners early, clusters under cap), `spread` (max angular spread from richest —
   best diversity but winners late), `rootspread` (spread only at depth 0), `density`
   (bonus ÷ free-metre detour), `sector` (angular round-robin, bonus within — best single
   top but worse tail/sum). Override e.g. `MOSES_ORDER=bonus` to roll back. NB: orderings
   that break score ties differently (`anticluster`, `sector`) can return an *equal-score*
   different geometry on a completing query — score-equivalent, not a regression.
4. **Length prune** (in `PrefixDfs`): `partialMeters` is the summed `FreeMeters` along
   the prefix — a true lower bound on the route so far. A prefix (and its whole subtree)
   is abandoned the moment `partialMeters + FreeMeters(current→stop→goal) > maxLength`,
   because routing only adds length from here on. This is admissible (free distance ≤ any
   real path), so it never drops a valid route — it just skips building/scoring routes
   that would overrun the quota. (For the d8011 benchmark: full enumeration 46 s / 4178
   A*; prefix sharing 20 s / 1826; + this prune **7 s / 677 A***, all 5 routes identical.)
5. **Record + enrich** (`TRouteRecorder`) — score the built path; if it fits the length
   window, greedily fold in nearby unused POIs (each kept only if it raises the score and
   still fits), then store as a candidate.

**Incremental scoring** (`TIncrementalScorer`, `algorithms/incremental_scorer.*`): the
prefix DFS scores **incrementally** rather than re-scoring the whole route at every Close.
A leg is scored once as the prefix grows (`PushLeg`) and rolled back on backtrack
(`PopLeg`); a Close scores the prefix + closing leg via `ScoreClose` without committing
the closing leg. It mirrors `TRouteScorer`'s maths exactly so the result is **bit-identical**
to scoring from scratch — the re-walk coverage grid is journalled for rollback, the POI
closest-point/arc are a running minimum over legs, and the arc rides one running
cumulative sum so floating-point grouping matches. Verified bit-for-bit against from-scratch
across 11 IdF stations (`tools/route_regression.py`; only budget-capped queries vary, as
their exploration depth is wall-clock dependent). ~15–40% faster on completing searches
(e.g. Bourg-la-Reine 43 s → ~35 s). Scoring was the dominant solver cost (≈49–86% of the
search), and within it POI scoring dominates on dense routes (each POI scans the whole
polyline for its closest point). Enrichment (`InsertExtra`) still scores from scratch — it
is a small tail (~4% on the heavy case) and a mid-route insertion ripples arcs/coverage
globally, so it is not worth making incremental.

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
  `algorithms/poi_combination.h` (`TPoiCombinationParams`), plus the candidate spread
  (`solverCandidateSpreadMeters`) and the revisit penalty (`revisitEdgePenalty`, which
  already kills retraced out-and-backs). (The old `branch_and_bound` solver has been
  removed — `poi_combination` is the only one.)
- **Border hikes across regions**: each tile is produced by exactly one region by
  centre; no cross-PBF merge yet (Geofabrik extracts overlap a bit, so usually fine).
- **Elevation** is best-effort (public open-elevation; final routes only).
- **Google Maps** link is best-effort waypoints (can't draw the exact off-road path);
  the in-app Leaflet map + GPX are authoritative.
- `"other"` POI bonus (500) is a placeholder to calibrate.

## Verify quickly

`cd backend && make test` (102/102). Then `make run` + `cd frontend && npm run dev`,
open http://localhost:5173, search near "Saint-Rémy-lès-Chevreuse". First PBF search
downloads the IdF extract (~minutes once); afterwards tiles are cached and instant.
