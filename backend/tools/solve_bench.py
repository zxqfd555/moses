#!/usr/bin/env python3
"""Solver-time benchmark for moses.

Runs each station loop several times against a RUNNING server and reports the
solver time (min + median over the reps), plus the contracted-graph size and A*
call count that explain it. Single solveMs samples are noisy (run-to-run spread of
~2x), so we take a few and report the min (most stable) and median.

Budget-capped queries (dense urban that exhaust the solve budget) are run once —
their time is the budget, not a search-speed signal — and flagged [capped].

Usage:
    python3 tools/solve_bench.py [--reps 4] [--server URL] [--label "prune ON"]
"""
import argparse
import statistics
import time

from route_regression import QUERIES, MIN_LEN, MAX_LEN, MAX_ROUTES, MAX_SOLVE, post, get


def run_once(server, q):
    body = {"start": q["start"], "minLengthMeters": MIN_LEN, "maxLengthMeters": MAX_LEN,
            "maxRoutes": MAX_ROUTES, "maxSolveSeconds": MAX_SOLVE}
    token = post(f"{server}/api/search", body)["token"]
    while True:
        d = get(f"{server}/api/search/{token}")
        if d.get("state") == "done":
            break
        time.sleep(1)
    dbg = d.get("debug", {})
    solve = d.get("solveMs", 0)
    return solve, dbg.get("contractedNodes"), dbg.get("aStarCalls"), \
        solve >= MAX_SOLVE * 1000 * 0.95


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server", default="http://localhost:8080")
    ap.add_argument("--reps", type=int, default=4)
    ap.add_argument("--label", default="")
    ap.add_argument("--only", default="", help="comma-separated name substrings to include")
    args = ap.parse_args()

    wanted = [s.strip().lower() for s in args.only.split(",") if s.strip()]
    queries = [q for q in QUERIES
               if not wanted or any(w in q["name"].lower() for w in wanted)]

    if args.label:
        print(f"# {args.label}", flush=True)
    print(f"{'query':26} {'solveMs min/median':20} {'contractedNodes':16} {'aStarCalls':11}", flush=True)
    for q in queries:
        ms, cn, ac, capped = [], None, None, False
        for _ in range(args.reps):
            m, c, a, cap = run_once(args.server, q)
            ms.append(m)
            cn, ac, capped = c, a, cap
            if cap:
                break  # budget-bound: one sample suffices
        med = int(statistics.median(ms))
        tag = " [capped]" if capped else ""
        print(f"  {q['name']:26} {f'{min(ms)}/{med}':20} {str(cn):16} {str(ac):11}{tag}", flush=True)


if __name__ == "__main__":
    main()
