// The "please wait" screen. It polls the backend once a second and, when the
// search finishes, redirects to the results page automatically.

import { useEffect, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";

import { pollSearch } from "../api";
import type { JobStatus } from "../types";

export default function Searching() {
  const { token } = useParams<{ token: string }>();
  const navigate = useNavigate();
  const [status, setStatus] = useState<JobStatus | null>(null);
  const [error, setError] = useState("");

  useEffect(() => {
    if (!token) return;
    let cancelled = false;

    // Poll every second until the job is done or errors out.
    const tick = async () => {
      try {
        const s = await pollSearch(token);
        if (cancelled) return;
        setStatus(s);
        if (s.state === "done") {
          navigate(`/results/${token}`);
        } else if (s.state === "error") {
          setError(s.error || "Something went wrong.");
        }
      } catch (e) {
        if (!cancelled) setError(String(e));
      }
    };

    tick();
    const id = window.setInterval(tick, 1000);
    return () => {
      cancelled = true;
      window.clearInterval(id);
    };
  }, [token, navigate]);

  // Friendly description of the current phase.
  let phase = "Starting…";
  let downloadPct: number | null = null;
  if (status?.state === "downloading") {
    const done = status.downloadBytes ?? 0;
    const total = status.downloadTotalBytes ?? 0;
    const mb = (b: number) => (b / (1024 * 1024)).toFixed(0);
    phase = "Downloading map (one-time)";
    if (total > 0) {
      downloadPct = Math.min(100, Math.round((done / total) * 100));
      phase += ` — ${mb(done)} / ${mb(total)} MB`;
    } else if (done > 0) {
      phase += ` — ${mb(done)} MB`;
    }
  } else if (status?.state === "preparing") {
    phase = "Preparing the map around you…";
    if (status.tilesTotal) {
      phase += ` (${status.tilesDone ?? 0}/${status.tilesTotal} tiles)`;
    }
  } else if (status?.state === "solving") {
    phase = "Finding the best routes for you…";
  }

  return (
    <div className="searching">
      <div className="searching-overlay" />
      <div className="searching-content">
        {!error ? (
          <>
            <div className="spinner" />
            <h2>Finding the best routes for you</h2>
            <p>{phase}</p>
            {downloadPct !== null && (
              <div className="progress-bar">
                <div className="progress-fill" style={{ width: `${downloadPct}%` }} />
              </div>
            )}
          </>
        ) : (
          <>
            <h2>We hit a snag</h2>
            <p className="error">{error}</p>
            <button className="primary" onClick={() => navigate("/")}>
              Try again
            </button>
          </>
        )}
      </div>
    </div>
  );
}
