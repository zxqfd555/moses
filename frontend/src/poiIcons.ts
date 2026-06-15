// Maps a POI to a meaningful emoji icon so you can tell at a glance what each
// stop on the route is (a castle, a viewpoint, water, toilets, …). Using emoji
// in a Leaflet divIcon means no external image assets to manage.

import L from "leaflet";
import type { Poi } from "./types";

// subtype (preferred, more specific) or kind -> emoji.
const EMOJI: Record<string, string> = {
  // scenic POIs
  castle: "🏰",
  viewpoint: "🔭",
  peak: "⛰️",
  belvedere: "🔭",
  attraction: "📸",
  touristattraction: "📸",
  beach: "🏖️",
  museum: "🏛️",
  gallery: "🖼️",
  artwork: "🎨",
  monument: "🗿",
  memorial: "🕯️",
  ruins: "🏚️",
  monastery: "⛪",
  archaeological_site: "🏺",
  church: "⛪",
  garden: "🌷",
  picnic_site: "🧺",
  // amenities
  water: "🚰",
  drinkingwater: "🚰",
  spring: "💧",
  fountain: "⛲",
  toilets: "🚻",
  picnic_table: "🧺",
};

export function poiEmoji(poi: Poi): string {
  const key = (poi.subtype || poi.kind || "").toLowerCase();
  return EMOJI[key] ?? "📍";
}

// "drinking_water" -> "Drinking Water"
export function prettyLabel(s: string): string {
  return s.replace(/_/g, " ").replace(/\b\w/g, (c) => c.toUpperCase());
}

// A short human title for a POI: its name, else its subtype, else its kind.
export function poiTitle(poi: Poi): string {
  if (poi.name) return poi.name;
  if (poi.subtype) return prettyLabel(poi.subtype);
  return prettyLabel(poi.kind);
}

// Singular display label per subtype/kind, for the route's "what you'll see" list.
const LABEL: Record<string, string> = {
  castle: "Castle",
  viewpoint: "Viewpoint",
  peak: "Peak",
  belvedere: "Viewpoint",
  attraction: "Attraction",
  touristattraction: "Attraction",
  beach: "Beach",
  museum: "Museum",
  gallery: "Gallery",
  artwork: "Sculpture",
  monument: "Monument",
  memorial: "Memorial",
  ruins: "Ruin",
  monastery: "Monastery",
  archaeological_site: "Archaeological site",
  church: "Church",
  garden: "Garden",
  picnic_site: "Picnic site",
  water: "Water fountain",
  drinkingwater: "Water fountain",
  spring: "Spring",
  fountain: "Fountain",
  toilets: "Toilet",
  picnic_table: "Picnic table",
};

export function categoryLabel(poi: Poi): string {
  const key = (poi.subtype || poi.kind || "").toLowerCase();
  return LABEL[key] ?? prettyLabel(key || "point");
}

// A Leaflet divIcon showing the emoji in a small white badge.
export function poiDivIcon(poi: Poi): L.DivIcon {
  return L.divIcon({
    html: `<div class="poi-pin">${poiEmoji(poi)}</div>`,
    className: "poi-pin-wrap", // strips Leaflet's default styling
    iconSize: [28, 28],
    iconAnchor: [14, 14],
    popupAnchor: [0, -14],
  });
}
