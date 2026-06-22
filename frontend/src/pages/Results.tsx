// The results page: fetch the finished job and show up to five distinct routes
// as cards (already sorted best-score-first by the backend).

import { useCallback, useEffect, useState } from "react";
import { Link, useParams } from "react-router-dom";

import RouteCard from "../components/RouteCard";
import ErrorNotice from "../components/ErrorNotice";
import { pollSearch } from "../api";
import { DEBUG } from "../config";
import type { JobStatus } from "../types";

export default function Results() {
  const { token } = useParams<{ token: string }>();
  const [status, setStatus] = useState<JobStatus | null>(null);
  const [error, setError] = useState<unknown>(null);

  const load = useCallback(() => {
    if (!token) return;
    setError(null);
    setStatus(null);
    pollSearch(token)
      .then(setStatus)
      .catch((e) => setError(e));
  }, [token]);

  useEffect(load, [load]);

  if (error) return <div className="results"><ErrorNotice error={error} onRetry={load} /></div>;
  if (!status) return <div className="results"><p>Loading…</p></div>;

  const routes = status.routes ?? [];

  return (
    <div className="results">
      <header className="results-header">
        {/* The form is preserved in sessionStorage, so a new search keeps the
            previous input — handy when no routes were found. */}
        <Link to="/" className="back-link">
          ← New search
        </Link>
        <h2>{routes.length > 0 ? "Your routes" : "No routes found"}</h2>
      </header>

      {routes.length === 0 && (
        <p className="empty">
          {status.message ||
            "We couldn't find a good route here. Try a different area or length — your input has been kept."}
        </p>
      )}

      <div className="route-list">
        {routes.map((route, i) => (
          <RouteCard key={i} token={token!} index={i} route={route} />
        ))}
      </div>

      {/* Footer: the request ID (so it can be reported for diagnosis) and, in
          debug mode, how many candidate walks the solver explored and how long. */}
      <footer className="debug-footer">
        {DEBUG && status.nodesExplored !== undefined && (
          <div>
            explored {status.nodesExplored.toLocaleString("en-US")} candidate routes
            {status.solveMs !== undefined && ` in ${(status.solveMs / 1000).toFixed(1)}s`}
          </div>
        )}
        <div className="request-id">
          Request ID: <code>{token}</code>
        </div>
      </footer>
    </div>
  );
}
