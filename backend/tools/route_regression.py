#!/usr/bin/env python3
"""Route regression harness for moses.

Runs a fixed set of loop searches against a RUNNING server and compares the
resulting routes against a saved baseline — so we can check, WITHOUT rebuilding,
that an optimisation does not make routes worse.

Usage:
    # record the current routes as the reference (do this on a known-good build)
    python3 tools/route_regression.py --record

    # check the running server against the reference (default)
    python3 tools/route_regression.py
    #   exit code 0 = no regression, 1 = some query degraded

Options:
    --server URL      base URL (default http://localhost:8080)
    --baseline PATH   baseline JSON (default tools/route_regression_baseline.json)
    --tol FRAC        relative score tolerance for "not worse" (default 0.002)

Notes:
  * A query that finishes within its solve budget is DETERMINISTIC, so we expect
    its routes to be bit-identical (same scores AND same polylines). These are the
    strong regression signal.
  * A query that hits the budget cap (dense urban) explores as far as wall-clock
    allows, so its routes legitimately vary run-to-run; we compare those by score
    with tolerance and never hard-fail on them (flagged CAPPED).
  * The baseline must be re-recorded on purpose whenever scoring changes (then the
    routes SHOULD change) — that is expected; this tool is for the periods in
    between, while optimising, when routes must stay put.
"""
import argparse
import hashlib
import json
import os
import sys
import time
import urllib.request

# Fixed test set: 7–21 km loops. Île-de-France stations PLUS railway stations across
# France (so the full-France pack's coverage is exercised, not just the IdF suburbs).
# Coordinates frozen here so the baseline is stable.
QUERIES = [
    {"name": "Saint-Rémy-lès-Chevreuse", "start": [48.7027301, 2.0709126]},
    {"name": "Gif-sur-Yvette RER",       "start": [48.6983128, 2.1367168]},
    {"name": "Rambouillet gare",         "start": [48.6434506, 1.8323489]},
    {"name": "Bourg-la-Reine RER",       "start": [48.7801956, 2.3131575]},
    {"name": "Châtelet",                 "start": [48.8587782, 2.3474106]},
    {"name": "Versailles Château",       "start": [48.8003009, 2.1290402]},
    {"name": "Meudon gare",              "start": [48.8079618, 2.2409903]},
    {"name": "Sceaux RER",               "start": [48.7799386, 2.2814963]},
    {"name": "Étampes gare",             "start": [48.4368720, 2.1604064]},
    {"name": "Cergy Préfecture RER",     "start": [49.0359846, 2.0803474]},
    {"name": "Combs-la-Ville gare",      "start": [48.6682517, 2.5479684]},
    # Across France — exercise the full-France pack beyond the Paris region.
    {"name": "Marseille-Saint-Charles",  "start": [43.3027500, 5.3805000]},
    {"name": "Lyon Part-Dieu",           "start": [45.7605700, 4.8593500]},
    {"name": "Clermont-Ferrand gare",    "start": [45.7699800, 3.1018300]},
    {"name": "Étretat (seafront)",       "start": [49.7073000, 0.2047000]},
]
# MAX_SOLVE must match the server's MaxSolveSecondsCap (job_worker.h): the server hard-
# caps a solve there regardless of the requested budget, so a query that runs to the cap
# is wall-clock-dependent and must be detected as `capped` (compared by score, never a
# hard fail). Setting this higher than the server cap mis-classifies a capped query as
# deterministic and spuriously hard-fails it.
MIN_LEN, MAX_LEN, MAX_ROUTES, MAX_SOLVE = 7000, 21000, 5, 60


def post(url, body):
    req = urllib.request.Request(url, data=json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json"})
    return json.load(urllib.request.urlopen(req))


def get(url):
    return json.load(urllib.request.urlopen(url))


def run_query(server, q):
    body = {"start": q["start"], "minLengthMeters": MIN_LEN, "maxLengthMeters": MAX_LEN,
            "maxRoutes": MAX_ROUTES, "maxSolveSeconds": MAX_SOLVE}
    token = post(f"{server}/api/search", body)["token"]
    while True:
        d = get(f"{server}/api/search/{token}")
        if d.get("state") == "done":
            break
        time.sleep(1)
    routes = []
    for r in d.get("routes", []):
        poly = r.get("polyline")
        routes.append({
            "score": round(r.get("score", 0.0), 1),
            "lengthMeters": round(r.get("lengthMeters", 0.0)),
            "forestMeters": round(r.get("forestMeters", 0.0)),
            "hash": hashlib.md5(json.dumps(poly, sort_keys=True).encode()).hexdigest()[:10],
        })
    solve_ms = d.get("solveMs", 0)
    return {
        "solveMs": solve_ms,
        "capped": solve_ms >= MAX_SOLVE * 1000 * 0.95,
        "graphNodes": d.get("debug", {}).get("graphNodes"),
        "routes": routes,
    }


def classify(base, now, tol):
    """Return (status, detail). status in IDENTICAL/IMPROVED/CHANGED/DEGRADED."""
    b, n = base["routes"], now["routes"]
    if [r["hash"] for r in b] == [r["hash"] for r in n] and \
       [r["score"] for r in b] == [r["score"] for r in n]:
        return "IDENTICAL", ""
    bs = [r["score"] for r in b]
    ns = [r["score"] for r in n]
    # Compare rank-for-rank on score; a missing rank counts as score 0.
    worst = 0.0
    for i in range(max(len(bs), len(ns))):
        bv = bs[i] if i < len(bs) else 0.0
        nv = ns[i] if i < len(ns) else 0.0
        if bv > 0:
            worst = min(worst, (nv - bv) / bv)
    if worst < -tol:
        return "DEGRADED", f"worst rank {worst*100:+.2f}%"
    if ns and bs and (sum(ns) > sum(bs) or len(ns) > len(bs)):
        return "IMPROVED", f"sum {100*(sum(ns)-sum(bs))/sum(bs):+.1f}%"
    return "CHANGED", f"worst rank {worst*100:+.2f}%"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server", default="http://localhost:8080")
    ap.add_argument("--baseline", default=os.path.join(os.path.dirname(__file__),
                                                       "route_regression_baseline.json"))
    ap.add_argument("--record", action="store_true")
    ap.add_argument("--tol", type=float, default=0.002)
    args = ap.parse_args()

    results = {}
    for q in QUERIES:
        print(f"running {q['name']} ...", flush=True)
        results[q["name"]] = run_query(args.server, q)

    if args.record:
        with open(args.baseline, "w") as f:
            json.dump(results, f, indent=2)
        print(f"\nrecorded baseline -> {args.baseline}")
        for q in QUERIES:
            r = results[q["name"]]
            tag = " [capped]" if r["capped"] else ""
            print(f"  {q['name']:26} nodes={r['graphNodes']} solveMs={r['solveMs']}{tag} "
                  f"scores={[x['score'] for x in r['routes']]}")
        return 0

    with open(args.baseline) as f:
        baseline = json.load(f)

    print(f"\n{'query':26} {'status':10} graphNodes(base->now)        detail")
    degraded = False
    for q in QUERIES:
        name = q["name"]
        now = results[name]
        base = baseline.get(name)
        if base is None:
            print(f"  {name:26} NO-BASELINE")
            continue
        status, detail = classify(base, now, args.tol)
        # Never hard-fail on capped queries (their depth is wall-clock dependent).
        if status == "DEGRADED" and (now["capped"] or base.get("capped")):
            status, detail = "CAPPED?", detail + " (budget-capped, ignored)"
        if status == "DEGRADED":
            degraded = True
        bn, nn = base.get("graphNodes"), now["graphNodes"]
        print(f"  {name:26} {status:10} {str(bn)+'->'+str(nn):24} {detail}")

    print("\nRESULT:", "DEGRADED — routes got worse" if degraded else "OK — no regression")
    return 1 if degraded else 0


if __name__ == "__main__":
    sys.exit(main())
