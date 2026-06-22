// Full-screen interactive map for a single route, with its stats and actions.

import { useCallback, useEffect, useState } from "react";
import { Link, useParams } from "react-router-dom";

import RouteMap from "../components/RouteMap";
import ShareButton from "../components/ShareButton";
import ErrorNotice from "../components/ErrorNotice";
import { googleMapsUrl, gpxUrl, pollSearch } from "../api";
import { DEBUG } from "../config";
import type { Route } from "../types";

export default function RoutePage() {
  const { token, index } = useParams<{ token: string; index: string }>();
  const [route, setRoute] = useState<Route | null>(null);
  const [error, setError] = useState<unknown>(null);

  const load = useCallback(() => {
    if (!token || index === undefined) return;
    setError(null);
    setRoute(null);
    pollSearch(token)
      .then((status) => {
        const r = status.routes?.[Number(index)];
        if (r) setRoute(r);
        else setError(new Error("Route not found."));
      })
      .catch((e) => setError(e));
  }, [token, index]);

  useEffect(load, [load]);

  if (error)
    return (
      <div className="results">
        <ErrorNotice error={error} onRetry={load} homeTo={`/results/${token}`} />
      </div>
    );
  if (!route) return <div className="results"><p>Loading…</p></div>;

  const km = (route.lengthMeters / 1000).toFixed(1);

  return (
    <div className="route-page">
      <div className="route-page-bar">
        <Link to={`/results/${token}`} className="back-link">
          ← Back to routes
        </Link>
        <span className="route-page-stats">
          {km} km · ▲ {Math.round(route.elevationGainMeters)} m · ▼{" "}
          {Math.round(route.elevationLossMeters)} m
          {DEBUG && ` · score ${Math.round(route.score)}`}
        </span>
        <span className="route-page-actions">
          <ShareButton token={token!} index={Number(index)} route={route} />
          <a href={gpxUrl(token!, Number(index))}>Download GPX</a>
          <a href={googleMapsUrl(route)} target="_blank" rel="noreferrer">
            Google Maps
          </a>
        </span>
      </div>
      <div className="route-page-map">
        <RouteMap polyline={route.polyline} pois={route.pois} interactive height="100%" />
      </div>
    </div>
  );
}
