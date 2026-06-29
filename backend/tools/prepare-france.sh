#!/usr/bin/env bash
#
# Prepare the offline routing map for a region (default: all of metropolitan France)
# on a fresh server. This is a ONE-TIME step per server / per map refresh.
#
# What it does:
#   * Builds the server (release).
#   * Downloads the needed Geofabrik .osm.pbf extracts once (into maps_cache/extracts),
#     then tiles them into a single PACKED BINARY store: <pack>.dat + <pack>.sqlite.
#     The tiles are pre-classified binary (no JSON), so searches read them by seek
#     with no download/extract/parse at request time.
#
# After it finishes, run the server pointed at the pack:
#   MOSES_TILE_PACK=maps_cache/france_pack ./build/Release/moses_server
#
# Usage:
#   tools/prepare-france.sh                       # all of France -> maps_cache/france_pack
#   REGION=ile-de-france tools/prepare-france.sh  # a single Geofabrik region (faster, smaller)
#   MOSES_PREPARE_BATCH=48 tools/prepare-france.sh # lower RAM use (slower); default 96
#
# Resources (all of France):
#   * Network: ~6 GB of Geofabrik extracts downloaded on the FIRST run (then cached).
#   * Disk:    ~6 GB extracts + ~5.6 GB pack. The extracts can be deleted afterwards
#              (the pack is self-contained); a re-prep would re-download them.
#   * RAM:     ~3-7 GB peak per tiling pass at batch 96. On a < 8 GB box lower the batch
#              (MOSES_PREPARE_BATCH=48 or 32). Giant parent extracts (france-latest,
#              britain-and-ireland, ...) are skipped automatically, so coastal/border
#              tiles are simply absent — routes still build from the land tiles present.
#   * Time:    minutes-to-an-hour on a real server; several hours on a weak laptop.
#
# Prerequisites: the build toolchain on PATH (g++-12, cmake, conan, ninja) — see the
# "Toolchain" section of CLAUDE.md.
#
# Safe to re-run: already-prepared tiles are skipped (IsCached), so an interrupted run
# resumes where it left off. Bump only happens via the tile-version constant in code.

set -euo pipefail

# Run from the backend directory (this script lives in backend/tools/).
cd "$(dirname "$0")/.."

REGION="${REGION:-france}"
export MOSES_CACHE_DIR="${MOSES_CACHE_DIR:-maps_cache}"
export MOSES_TILE_PACK="${MOSES_TILE_PACK:-${MOSES_CACHE_DIR}/${REGION}_pack}"
export MOSES_PREPARE_BATCH="${MOSES_PREPARE_BATCH:-96}"

echo "==> Building server (release)"
make build

echo
echo "==> Preparing region '${REGION}'"
echo "    pack       = ${MOSES_TILE_PACK}{.dat,.sqlite}"
echo "    cache dir  = ${MOSES_CACHE_DIR}"
echo "    batch      = ${MOSES_PREPARE_BATCH} tiles/pass"
echo "    (first run downloads Geofabrik extracts — this can take a while)"
echo

./build/Release/moses_server --prepare "${REGION}"

echo
echo "==> Done. Pack files:"
ls -lh "${MOSES_TILE_PACK}.dat" "${MOSES_TILE_PACK}.sqlite" 2>/dev/null || {
    echo "    (no pack produced — check the log above)"; exit 1; }
echo
echo "Serve it with:"
echo "    MOSES_TILE_PACK=${MOSES_TILE_PACK} ./build/Release/moses_server"
