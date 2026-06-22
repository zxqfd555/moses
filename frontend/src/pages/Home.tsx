// The landing page: pick a start (and optional end), tweak length / debug
// options, and launch a search. On submit we first check whether the area needs
// a one-time map download (and confirm with the user if so), then POST the
// request, get a token, and navigate to the searching screen.
//
// Two cross-cutting behaviours live here too:
//   * the form is persisted to sessionStorage (formStore) so Back after a
//     no-results search restores the user's input;
//   * a maintenance flag from /api/config can close the page entirely.

import { useEffect, useState } from "react";
import { useNavigate } from "react-router-dom";

import PlaceInput from "../components/PlaceInput";
import { checkDownload, getConfig, startSearch } from "../api";
import { haversineMeters } from "../geo";
import { loadForm, saveForm } from "../formStore";
import {
  DEBUG,
  DEFAULT_MAX_KM,
  DEFAULT_MAX_ROUTES,
  DEFAULT_MAX_SOLVE_SECONDS,
  DEFAULT_MIN_KM,
} from "../config";
import type { DownloadCheck, SearchRequest, Suggestion } from "../types";

// "ural-fed-district" -> "Ural Federal District" for a friendlier prompt.
function prettyRegion(name: string): string {
  return name
    .replace(/-/g, " ")
    .replace(/\bfed\b/gi, "Federal")
    .replace(/\b\w/g, (c) => c.toUpperCase());
}

export default function Home() {
  const navigate = useNavigate();

  // Restore any previously entered form (so Back keeps the user's input).
  const saved = loadForm();
  const [start, setStart] = useState<Suggestion | null>(saved?.start ?? null);
  const [end, setEnd] = useState<Suggestion | null>(saved?.end ?? null);
  const [minKm, setMinKm] = useState(saved?.minKm ?? DEFAULT_MIN_KM);
  const [maxKm, setMaxKm] = useState(saved?.maxKm ?? DEFAULT_MAX_KM);
  const [maxRoutes, setMaxRoutes] = useState(saved?.maxRoutes ?? DEFAULT_MAX_ROUTES);
  const [maxSeconds, setMaxSeconds] = useState(saved?.maxSeconds ?? DEFAULT_MAX_SOLVE_SECONDS);
  const [error, setError] = useState("");
  const [submitting, setSubmitting] = useState(false);

  // Maintenance flag (null = still checking). On any failure we treat the site
  // as open rather than locking everyone out.
  const [maintenance, setMaintenance] = useState<boolean | null>(null);

  // When the area needs a map download, we hold the request and ask the user to
  // confirm before kicking it off.
  const [pendingReq, setPendingReq] = useState<SearchRequest | null>(null);
  const [downloadInfo, setDownloadInfo] = useState<DownloadCheck | null>(null);

  useEffect(() => {
    getConfig().then((c) => setMaintenance(c.maintenance));
  }, []);

  // Persist the form on every change, so it can be restored after navigation.
  useEffect(() => {
    saveForm({ start, end, minKm, maxKm, maxRoutes, maxSeconds });
  }, [start, end, minKm, maxKm, maxRoutes, maxSeconds]);

  // POST the search and move to the waiting screen.
  async function launch(req: SearchRequest) {
    setSubmitting(true);
    try {
      const token = await startSearch(req);
      navigate(`/searching/${token}`);
    } catch {
      setError("Couldn't start the search. Something broke on our side — we're already fixing it. Please try again.");
      setSubmitting(false);
    }
  }

  async function handleSubmit() {
    if (!start) {
      setError("Please choose a start point.");
      return;
    }
    if (minKm > maxKm) {
      setError("Minimum length can't exceed the maximum.");
      return;
    }
    // For an A→B search, the straight-line gap is the shortest any route can be.
    // If it already exceeds the max length, no route can fit — fail fast.
    if (end) {
      const straightKm = haversineMeters([start.lat, start.lon], [end.lat, end.lon]) / 1000;
      if (straightKm > maxKm) {
        setError(
          `Start and end are ${straightKm.toFixed(1)} km apart in a straight line, ` +
            `which is farther than the maximum length (${maxKm} km). ` +
            `Increase the max length or choose closer points.`,
        );
        return;
      }
    }
    setError("");

    const req: SearchRequest = {
      start: [start.lat, start.lon],
      end: end ? [end.lat, end.lon] : undefined,
      minLengthMeters: minKm * 1000,
      maxLengthMeters: maxKm * 1000,
      maxRoutes,
      maxSolveSeconds: maxSeconds,
    };

    // First find out if we'd have to download a regional map. If so, ask first.
    setSubmitting(true);
    const check = await checkDownload(req);
    setSubmitting(false);
    if (check.needsDownload) {
      setPendingReq(req);
      setDownloadInfo(check);
      return;
    }
    launch(req);
  }

  function confirmDownload() {
    if (!pendingReq) return;
    const req = pendingReq;
    setDownloadInfo(null);
    setPendingReq(null);
    launch(req);
  }

  function cancelDownload() {
    setDownloadInfo(null);
    setPendingReq(null);
  }

  // Maintenance: the home page is closed. Show a calm "stay tuned" notice.
  if (maintenance) {
    return (
      <div className="home">
        <div className="home-overlay" />
        <div className="home-card maintenance-card">
          <div className="maintenance-emoji" aria-hidden>
            🛠️
          </div>
          <h1 className="brand">We'll be right back</h1>
          <p className="tagline">
            We're improving the resource right now to make your walks even more beautiful.
            Check back a little later — <strong>stay tuned</strong> 🌲
          </p>
        </div>
      </div>
    );
  }

  return (
    <div className="home">
      <div className="home-overlay" />
      <div className="home-card">
        <h1 className="brand">Hiker</h1>
        <p className="tagline">Find the most beautiful weekend walk near you.</p>

        <PlaceInput
          label="Start"
          placeholder="e.g. Saint-Rémy-lès-Chevreuse"
          value={start}
          onChange={setStart}
        />
        <PlaceInput
          label="End (optional — leave empty for a loop)"
          placeholder="Leave empty to return to the start"
          value={end}
          onChange={setEnd}
        />

        <div className="length-row">
          <div className="length-field">
            <label>Min length (km)</label>
            <input
              type="number"
              min={1}
              value={minKm}
              onChange={(e) => setMinKm(Number(e.target.value))}
            />
          </div>
          <div className="length-field">
            <label>Max length (km)</label>
            <input
              type="number"
              min={1}
              value={maxKm}
              onChange={(e) => setMaxKm(Number(e.target.value))}
            />
          </div>
          <div className="length-field">
            <label>How many routes</label>
            <input
              type="number"
              min={1}
              max={20}
              value={maxRoutes}
              onChange={(e) => setMaxRoutes(Number(e.target.value))}
            />
          </div>
        </div>

        {/* Debug control — bound how long the solver may run. */}
        {DEBUG && (
          <div className="debug-panel">
            <span className="debug-tag">debug</span>
            <div className="length-field">
              <label>Max solve time (s)</label>
              <input
                type="number"
                min={1}
                value={maxSeconds}
                onChange={(e) => setMaxSeconds(Number(e.target.value))}
              />
            </div>
          </div>
        )}

        {error && <div className="error">{error}</div>}

        <button className="primary" onClick={handleSubmit} disabled={submitting}>
          {submitting ? "Starting…" : "Find routes"}
        </button>
      </div>

      {/* One-time map download confirmation. */}
      {downloadInfo && (
        <div className="modal-backdrop" onClick={cancelDownload}>
          <div className="modal" onClick={(e) => e.stopPropagation()}>
            <h3>
              Download {downloadInfo.regions.length > 1 ? "maps" : "map"} for this route?
            </h3>
            <p>
              Your search area reaches into{" "}
              {downloadInfo.regions.length > 1 ? (
                <>
                  <strong>{downloadInfo.regions.length} map regions</strong>
                </>
              ) : (
                "a map region"
              )}{" "}
              we don't have offline yet
              {downloadInfo.approxSizeMb > 0 && (
                <> (about <strong>{downloadInfo.approxSizeMb} MB</strong> total)</>
              )}
              . We only fetch what's missing — maps you've already downloaded are reused.
              It's a one-time download, cached for instant searches afterwards.
            </p>
            {downloadInfo.regions.length > 0 && (
              <ul className="modal-regions">
                {downloadInfo.regions.map((r) => (
                  <li key={r.name}>
                    {prettyRegion(r.name)}
                    {r.approxSizeMb > 0 && <span className="muted"> · ~{r.approxSizeMb} MB</span>}
                  </li>
                ))}
              </ul>
            )}
            {downloadInfo.regions.length > 1 && (
              <p className="modal-hint">
                Border areas like this span several map regions — that's why more than one
                can be needed. A shorter route may stay within the maps you already have.
              </p>
            )}
            <div className="modal-actions">
              <button className="secondary" onClick={cancelDownload}>
                Cancel
              </button>
              <button className="primary" onClick={confirmDownload}>
                Download &amp; search
              </button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
