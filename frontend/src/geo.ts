// Small geo helpers shared on the client. Kept independent of the backend so we
// can sanity-check a request before sending it.

import type { LatLon } from "./types";

// Great-circle distance between two [lat, lon] points, in meters.
export function haversineMeters(a: LatLon, b: LatLon): number {
  const R = 6371000; // Earth radius (m)
  const toRad = (d: number) => (d * Math.PI) / 180;
  const dLat = toRad(b[0] - a[0]);
  const dLon = toRad(b[1] - a[1]);
  const lat1 = toRad(a[0]);
  const lat2 = toRad(b[0]);
  const h =
    Math.sin(dLat / 2) ** 2 + Math.cos(lat1) * Math.cos(lat2) * Math.sin(dLon / 2) ** 2;
  return 2 * R * Math.asin(Math.min(1, Math.sqrt(h)));
}
