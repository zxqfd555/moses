// Renders a route's exact polyline on free OpenStreetMap tiles with Leaflet.
// Used both for the small card previews and the full interactive page.

import { useEffect } from "react";
import { CircleMarker, MapContainer, Marker, Polyline, Popup, TileLayer, useMap } from "react-leaflet";
import "leaflet/dist/leaflet.css";

import type { LatLon, Poi } from "../types";
import { poiDivIcon, poiTitle, prettyLabel } from "../poiIcons";

// Small helper child: fits the map to the route once it is rendered. It must be a
// child of <MapContainer> because it uses the useMap() hook.
function FitToRoute({ polyline }: { polyline: LatLon[] }) {
  const map = useMap();
  useEffect(() => {
    if (polyline.length > 0) {
      map.fitBounds(polyline as [number, number][], { padding: [20, 20] });
    }
  }, [map, polyline]);
  return null;
}

interface RouteMapProps {
  polyline: LatLon[];
  pois?: Poi[];
  amenities?: Poi[];
  // false for the static card preview, true for the full-page interactive map.
  interactive?: boolean;
  height?: string;
}

// One emoji marker with an informative popup (title, type, and a link if any).
function PoiMarker({ poi }: { poi: Poi }) {
  return (
    <Marker position={poi.location} icon={poiDivIcon(poi)}>
      <Popup>
        {poi.photoUrl && (
          <img
            className="poi-photo"
            src={poi.photoUrl}
            alt={poiTitle(poi)}
            loading="lazy"
            // Hide gracefully if the image 404s or is hotlink-blocked.
            onError={(e) => {
              (e.currentTarget as HTMLImageElement).style.display = "none";
            }}
          />
        )}
        <strong>{poiTitle(poi)}</strong>
        {poi.isHeritage && <span className="poi-badge">🏛️ heritage</span>}
        {poi.subtype && (
          <>
            <br />
            <span style={{ color: "#6b7a70" }}>{prettyLabel(poi.subtype)}</span>
          </>
        )}
        {poi.description && <p className="poi-desc">{poi.description}</p>}
        {poi.link && (
          <>
            <br />
            <a href={poi.link} target="_blank" rel="noreferrer">
              More info ↗
            </a>
          </>
        )}
      </Popup>
    </Marker>
  );
}

export default function RouteMap({
  polyline,
  pois = [],
  amenities = [],
  interactive = true,
  height = "100%",
}: RouteMapProps) {
  const start = polyline[0];
  const end = polyline[polyline.length - 1];

  // Water already shows up under amenities, so skip the scored drinking-water POIs
  // here to avoid two markers on the same spot.
  const scenicPois = pois.filter((p) => p.kind !== "drinkingWater");

  return (
    <MapContainer
      // A sensible default center; FitToRoute overrides it immediately.
      center={start ?? [48.8566, 2.3522]}
      zoom={13}
      style={{ height, width: "100%" }}
      // Previews are non-interactive so the cards feel like images.
      dragging={interactive}
      scrollWheelZoom={interactive}
      doubleClickZoom={interactive}
      zoomControl={interactive}
      attributionControl={interactive}
    >
      <TileLayer
        url="https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png"
        attribution='&copy; OpenStreetMap contributors'
      />

      {/* The route itself. */}
      <Polyline positions={polyline as [number, number][]} pathOptions={{ color: "#2f7d3a", weight: 5, opacity: 0.85 }} />

      {/* Start (green) and end (red) markers. */}
      {start && <CircleMarker center={start} radius={7} pathOptions={{ color: "#1b5e20", fillColor: "#43a047", fillOpacity: 1 }} />}
      {end && <CircleMarker center={end} radius={7} pathOptions={{ color: "#7f1d1d", fillColor: "#e53935", fillOpacity: 1 }} />}

      {/* Scenic POIs (castles, viewpoints, …) and convenience amenities (water,
          toilets, picnic tables) — each with a meaningful emoji icon. */}
      {scenicPois.map((poi, i) => (
        <PoiMarker key={`p${i}`} poi={poi} />
      ))}
      {amenities.map((poi, i) => (
        <PoiMarker key={`a${i}`} poi={poi} />
      ))}

      <FitToRoute polyline={polyline} />
    </MapContainer>
  );
}
