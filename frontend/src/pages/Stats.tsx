// Hidden internal dashboard at /stats (not linked from anywhere). Shows search
// volume for today / this week / all time, the most frequent start points,
// average solve time, and the average number of route variants returned.

import { useCallback, useEffect, useState } from "react";

import ErrorNotice from "../components/ErrorNotice";
import { getStats } from "../api";
import type { SearchStats, StatsBucket } from "../types";

function fmtMs(ms: number): string {
  if (!ms) return "—";
  return ms >= 1000 ? `${(ms / 1000).toFixed(1)} s` : `${Math.round(ms)} ms`;
}

function BucketCard({ title, b }: { title: string; b: StatsBucket }) {
  return (
    <div className="stat-card">
      <h3>{title}</h3>
      <div className="stat-big">{b.searches.toLocaleString("en-US")}</div>
      <div className="stat-sub">searches</div>
      <div className="stat-rows">
        <div>
          <span>Average time</span>
          <strong>{fmtMs(b.avgSolveMs)}</strong>
        </div>
        <div>
          <span>Average variants</span>
          <strong>{b.avgRoutes ? b.avgRoutes.toFixed(1) : "—"}</strong>
        </div>
      </div>
    </div>
  );
}

export default function Stats() {
  const [stats, setStats] = useState<SearchStats | null>(null);
  const [error, setError] = useState<unknown>(null);

  const load = useCallback(() => {
    setError(null);
    setStats(null);
    getStats()
      .then(setStats)
      .catch((e) => setError(e));
  }, []);

  useEffect(load, [load]);

  if (error)
    return (
      <div className="stats-page">
        <ErrorNotice error={error} onRetry={load} />
      </div>
    );
  if (!stats) return <div className="stats-page"><p>Loading statistics…</p></div>;

  return (
    <div className="stats-page">
      <header className="stats-header">
        <h1>Search statistics</h1>
        <button className="secondary" onClick={load}>
          Refresh
        </button>
      </header>

      <div className="stat-grid">
        <BucketCard title="Today" b={stats.today} />
        <BucketCard title="This week" b={stats.week} />
        <BucketCard title="All time" b={stats.allTime} />
      </div>

      <section className="stat-starts">
        <h2>Most frequent start points</h2>
        {stats.topStarts.length === 0 ? (
          <p className="empty">No data yet.</p>
        ) : (
          <ol className="starts-list">
            {stats.topStarts.map((s, i) => (
              <li key={i}>
                <a
                  href={`https://www.openstreetmap.org/?mlat=${s.lat}&mlon=${s.lon}#map=14/${s.lat}/${s.lon}`}
                  target="_blank"
                  rel="noreferrer"
                >
                  {s.lat.toFixed(3)}, {s.lon.toFixed(3)}
                </a>
                <span className="starts-count">{s.count.toLocaleString("en-US")}</span>
              </li>
            ))}
          </ol>
        )}
      </section>
    </div>
  );
}
