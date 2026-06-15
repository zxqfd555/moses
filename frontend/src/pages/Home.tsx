// The landing page: pick a start (and optional end), tweak length / debug
// options, and launch a search. On submit we POST the request, get a token, and
// navigate to the searching screen.

import { useState } from "react";
import { useNavigate } from "react-router-dom";

import PlaceInput from "../components/PlaceInput";
import { startSearch } from "../api";
import {
  DEBUG,
  DEFAULT_MAX_KM,
  DEFAULT_MAX_ROUTES,
  DEFAULT_MAX_SOLVE_SECONDS,
  DEFAULT_MIN_KM,
  DEFAULT_SOLVER,
  SOLVERS,
} from "../config";
import type { Suggestion } from "../types";

export default function Home() {
  const navigate = useNavigate();

  const [start, setStart] = useState<Suggestion | null>(null);
  const [end, setEnd] = useState<Suggestion | null>(null);
  const [minKm, setMinKm] = useState(DEFAULT_MIN_KM);
  const [maxKm, setMaxKm] = useState(DEFAULT_MAX_KM);
  const [maxRoutes, setMaxRoutes] = useState(DEFAULT_MAX_ROUTES);
  const [solver, setSolver] = useState(DEFAULT_SOLVER);
  const [maxSeconds, setMaxSeconds] = useState(DEFAULT_MAX_SOLVE_SECONDS);
  const [error, setError] = useState("");
  const [submitting, setSubmitting] = useState(false);

  async function handleSubmit() {
    if (!start) {
      setError("Please choose a start point.");
      return;
    }
    if (minKm > maxKm) {
      setError("Minimum length can't exceed the maximum.");
      return;
    }
    setError("");
    setSubmitting(true);
    try {
      const token = await startSearch({
        start: [start.lat, start.lon],
        end: end ? [end.lat, end.lon] : undefined,
        minLengthMeters: minKm * 1000,
        maxLengthMeters: maxKm * 1000,
        maxRoutes,
        solver,
        maxSolveSeconds: maxSeconds,
      });
      navigate(`/searching/${token}`);
    } catch (e) {
      setError(String(e));
      setSubmitting(false);
    }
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

        {/* Debug controls — let you pick the solver and bound its run time. */}
        {DEBUG && (
          <div className="debug-panel">
            <span className="debug-tag">debug</span>
            <div className="length-field">
              <label>Solver</label>
              <select value={solver} onChange={(e) => setSolver(e.target.value)}>
                {SOLVERS.map((s) => (
                  <option key={s.id} value={s.id}>
                    {s.label}
                  </option>
                ))}
              </select>
            </div>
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
    </div>
  );
}
