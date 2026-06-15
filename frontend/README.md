# Hiker — frontend

A small React + Vite + TypeScript single-page app. No framework magic, so you can
open any file and edit it directly.

## Run it

```bash
npm install
npm run dev      # dev server on http://localhost:5173, proxies /api -> :8080
```

Start the backend too (see `../backend`) so `/api/*` calls work. In dev, Vite
proxies them to `http://localhost:8080` (see `vite.config.ts`).

```bash
npm run build    # type-check + bundle into dist/
```

The backend can serve `dist/` directly:

```bash
cd ../backend && MOSES_STATIC_DIR=$(pwd)/../frontend/dist make run
```

## Where things live

```
src/
  config.ts            knobs: API base, default lengths, DEBUG flag, solver list
  types.ts             TypeScript shapes mirroring the backend JSON
  api.ts               every backend call (geocode, search, poll, GPX, Google Maps)
  components/
    PlaceInput.tsx     autocomplete text box (calls /api/geocode)
    RouteMap.tsx       Leaflet map of a route's exact polyline + POIs
    RouteCard.tsx      one route in the results grid
  pages/
    Home.tsx           the search form (start / end / length / debug panel)
    Searching.tsx      "finding routes…" screen, polls once a second
    Results.tsx        up to 5 route cards, sorted best-score first
    RoutePage.tsx      full-screen interactive map for one route
  styles.css           all styling (plain CSS, variables at the top)
```

## Debug mode

`DEBUG` in `config.ts` is on in this starter build. It shows each route's score,
how many candidate routes the solver explored, and a panel to pick the solver and
its max run time. Turn it off once you're happy with the output.
