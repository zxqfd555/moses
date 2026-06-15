// The results page: fetch the finished job and show up to five distinct routes
// as cards (already sorted best-score-first by the backend).

import { useEffect, useState } from "react";
import { Link, useParams } from "react-router-dom";

import RouteCard from "../components/RouteCard";
import { pollSearch } from "../api";
import { DEBUG } from "../config";
import type { JobStatus } from "../types";

export default function Results() {
  const { token } = useParams<{ token: string }>();
  const [status, setStatus] = useState<JobStatus | null>(null);
  const [error, setError] = useState("");

  useEffect(() => {
    if (!token) return;
    pollSearch(token).then(setStatus).catch((e) => setError(String(e)));
  }, [token]);

  if (error) return <div className="results"><p className="error">{error}</p></div>;
  if (!status) return <div className="results"><p>Loading…</p></div>;

  const routes = status.routes ?? [];

  return (
    <div className="results">
      <header className="results-header">
        <Link to="/" className="back-link">
          ← New search
        </Link>
        <h2>{routes.length > 0 ? "Your routes" : "No routes found"}</h2>
      </header>

      {routes.length === 0 && (
        <p className="empty">
          {status.message || "We couldn't find a good route here. Try a different area or length."}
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
            explored {status.nodesExplored.toLocaleString()} candidate routes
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
