// Sharing helpers for a route: social-network share URLs, copy-to-clipboard, and
// a self-contained canvas "story card" image (route geometry + POIs + stats),
// drawn without map tiles so there are no cross-origin/canvas-taint issues.

import { poiEmoji } from "./poiIcons";
import type { LatLon, Route } from "./types";

// Absolute URL of a route page, safe to paste anywhere.
export function routeShareUrl(token: string, index: number): string {
  return `${window.location.origin}/route/${token}/${index}`;
}

export function facebookShareUrl(url: string): string {
  return `https://www.facebook.com/sharer/sharer.php?u=${encodeURIComponent(url)}`;
}

export function twitterShareUrl(url: string, text: string): string {
  const params = new URLSearchParams({ url, text });
  return `https://twitter.com/intent/tweet?${params.toString()}`;
}

// Copy a string to the clipboard, with a legacy fallback for non-secure contexts.
export async function copyToClipboard(text: string): Promise<boolean> {
  try {
    if (navigator.clipboard && window.isSecureContext) {
      await navigator.clipboard.writeText(text);
      return true;
    }
  } catch {
    /* fall through to the legacy path */
  }
  try {
    const ta = document.createElement("textarea");
    ta.value = text;
    ta.style.position = "fixed";
    ta.style.opacity = "0";
    document.body.appendChild(ta);
    ta.select();
    const ok = document.execCommand("copy");
    document.body.removeChild(ta);
    return ok;
  } catch {
    return false;
  }
}

// --- Web Mercator (slippy-map) projection, matching OSM raster tiles so the
// route we draw lines up pixel-for-pixel with the map underneath. ---
const TILE = 256;
function lonToWorldX(lon: number, z: number): number {
  return ((lon + 180) / 360) * TILE * 2 ** z;
}
function latToWorldY(lat: number, z: number): number {
  const r = (lat * Math.PI) / 180;
  return ((1 - Math.log(Math.tan(r) + 1 / Math.cos(r)) / Math.PI) / 2) * TILE * 2 ** z;
}

// Bounding box of a set of points.
function bounds(pts: LatLon[]) {
  let minLat = Infinity,
    maxLat = -Infinity,
    minLon = Infinity,
    maxLon = -Infinity;
  for (const [lat, lon] of pts) {
    minLat = Math.min(minLat, lat);
    maxLat = Math.max(maxLat, lat);
    minLon = Math.min(minLon, lon);
    maxLon = Math.max(maxLon, lon);
  }
  return { minLat, maxLat, minLon, maxLon };
}

// Highest zoom at which the route's bbox still fits inside a w×h pixel box.
function fitZoom(b: ReturnType<typeof bounds>, w: number, h: number, pad: number): number {
  for (let z = 18; z >= 1; z--) {
    const spanX = Math.abs(lonToWorldX(b.maxLon, z) - lonToWorldX(b.minLon, z));
    const spanY = Math.abs(latToWorldY(b.minLat, z) - latToWorldY(b.maxLat, z));
    if (spanX <= w - 2 * pad && spanY <= h - 2 * pad) return z;
  }
  return 1;
}

// Load an <img> with CORS enabled (so it doesn't taint the canvas) and a hard
// timeout. Resolves null on error/timeout so one missing tile never blocks.
function loadImage(url: string, timeoutMs = 6000): Promise<HTMLImageElement | null> {
  return new Promise((resolve) => {
    const img = new Image();
    img.crossOrigin = "anonymous";
    const timer = window.setTimeout(() => resolve(null), timeoutMs);
    img.onload = () => {
      window.clearTimeout(timer);
      resolve(img);
    };
    img.onerror = () => {
      window.clearTimeout(timer);
      resolve(null);
    };
    img.src = url;
  });
}

// Draw a shareable 1080×1920 (Instagram story) PNG of the route and return it as
// a Blob. Pure canvas; no external images, so toBlob never taints.
export async function composeStoryImage(route: Route, subtitle?: string): Promise<Blob> {
  const W = 1080;
  const H = 1920;
  const canvas = document.createElement("canvas");
  canvas.width = W;
  canvas.height = H;
  const ctx = canvas.getContext("2d");
  if (!ctx) throw new Error("canvas 2d context unavailable");

  // Background gradient (forest greens).
  const bg = ctx.createLinearGradient(0, 0, 0, H);
  bg.addColorStop(0, "#234d2b");
  bg.addColorStop(1, "#0f2915");
  ctx.fillStyle = bg;
  ctx.fillRect(0, 0, W, H);

  // Header.
  ctx.fillStyle = "#ffffff";
  ctx.textAlign = "center";
  ctx.font = "700 96px 'Segoe UI', system-ui, sans-serif";
  ctx.fillText("Hiker", W / 2, 180);
  ctx.font = "400 40px 'Segoe UI', system-ui, sans-serif";
  ctx.fillStyle = "rgba(255,255,255,0.85)";
  ctx.fillText(subtitle || "My weekend walk", W / 2, 250);

  // Map panel (rounded card). Real OSM tiles fill it; the route draws on top.
  const panelX = 80;
  const panelY = 340;
  const panelW = W - 160;
  const panelH = 1080;
  const pad = 70;
  ctx.fillStyle = "#e8efe6"; // shows through if a tile is missing
  roundRect(ctx, panelX, panelY, panelW, panelH, 36);
  ctx.fill();

  // Choose a zoom that fits the route, then center the panel on the route's
  // bbox in world-pixel space at that zoom.
  const scenic = (route.pois || []).filter((p) => p.kind !== "drinkingWater").slice(0, 14);
  const b = bounds([...route.polyline, ...scenic.map((p) => p.location)]);
  const z = fitZoom(b, panelW, panelH, pad);
  const centerWX = (lonToWorldX(b.minLon, z) + lonToWorldX(b.maxLon, z)) / 2;
  const centerWY = (latToWorldY(b.minLat, z) + latToWorldY(b.maxLat, z)) / 2;
  const originX = centerWX - panelW / 2; // world-pixel at panel's left edge
  const originY = centerWY - panelH / 2; // world-pixel at panel's top edge
  // World pixel -> canvas coordinate.
  const toX = (wx: number) => panelX + wx - originX;
  const toY = (wy: number) => panelY + wy - originY;

  // Everything map-related is clipped to the rounded panel.
  ctx.save();
  roundRect(ctx, panelX, panelY, panelW, panelH, 36);
  ctx.clip();

  // Draw the OSM tiles covering the panel (best-effort; CORS-enabled so the
  // canvas stays exportable). Tiles load in parallel.
  const maxTile = 2 ** z - 1;
  const tx0 = Math.floor(originX / TILE);
  const tx1 = Math.floor((originX + panelW) / TILE);
  const ty0 = Math.floor(originY / TILE);
  const ty1 = Math.floor((originY + panelH) / TILE);
  const subs = ["a", "b", "c"];
  const jobs: Promise<void>[] = [];
  let si = 0;
  for (let tx = tx0; tx <= tx1; tx++) {
    for (let ty = ty0; ty <= ty1; ty++) {
      if (tx < 0 || ty < 0 || tx > maxTile || ty > maxTile) continue;
      const s = subs[si++ % subs.length];
      const url = `https://${s}.tile.openstreetmap.org/${z}/${tx}/${ty}.png`;
      const dx = toX(tx * TILE);
      const dy = toY(ty * TILE);
      jobs.push(
        loadImage(url).then((img) => {
          if (img) ctx.drawImage(img, dx, dy, TILE, TILE);
        }),
      );
    }
  }
  await Promise.all(jobs);

  // Slight dark veil so the bright route reads against busy map detail.
  ctx.fillStyle = "rgba(20,40,25,0.18)";
  ctx.fillRect(panelX, panelY, panelW, panelH);

  // Route polyline ON TOP of the map: a dark casing under a bright line so it
  // stands out over any background.
  const pts = route.polyline.map(([lat, lon]) => ({
    x: toX(lonToWorldX(lon, z)),
    y: toY(latToWorldY(lat, z)),
  }));
  if (pts.length > 1) {
    ctx.lineJoin = "round";
    ctx.lineCap = "round";
    ctx.beginPath();
    pts.forEach((p, i) => (i === 0 ? ctx.moveTo(p.x, p.y) : ctx.lineTo(p.x, p.y)));
    ctx.strokeStyle = "rgba(0,0,0,0.45)"; // casing
    ctx.lineWidth = 16;
    ctx.stroke();
    ctx.strokeStyle = "#39d36a"; // bright route
    ctx.lineWidth = 9;
    ctx.stroke();

    dot(ctx, pts[0], "#43a047", "#ffffff");
    dot(ctx, pts[pts.length - 1], "#e53935", "#ffffff");
  }

  // POI emoji markers, projected the same way so they sit on the route.
  ctx.font = "44px 'Segoe UI Emoji', 'Noto Color Emoji', sans-serif";
  ctx.textAlign = "center";
  ctx.textBaseline = "middle";
  for (const p of scenic) {
    ctx.fillText(
      poiEmoji(p),
      toX(lonToWorldX(p.location[1], z)),
      toY(latToWorldY(p.location[0], z)),
    );
  }
  ctx.textBaseline = "alphabetic";
  ctx.restore(); // drop the panel clip

  // Stats row.
  const km = (route.lengthMeters / 1000).toFixed(1);
  const gain = Math.round(route.elevationGainMeters);
  const forestPct =
    route.forestMeters && route.lengthMeters > 0
      ? Math.round((route.forestMeters / route.lengthMeters) * 100)
      : 0;
  ctx.fillStyle = "#ffffff";
  ctx.textAlign = "center";
  ctx.font = "700 72px 'Segoe UI', system-ui, sans-serif";
  ctx.fillText(`${km} km · ▲ ${gain} m · 🌲 ${forestPct}%`, W / 2, panelY + panelH + 150);

  const sights = scenic.length;
  if (sights > 0) {
    ctx.font = "400 44px 'Segoe UI', system-ui, sans-serif";
    ctx.fillStyle = "rgba(255,255,255,0.85)";
    ctx.fillText(`${sights} sights along the way`, W / 2, panelY + panelH + 220);
  }

  // Footer tagline.
  ctx.font = "400 36px 'Segoe UI', system-ui, sans-serif";
  ctx.fillStyle = "rgba(255,255,255,0.6)";
  ctx.fillText("Find your most beautiful walk", W / 2, H - 90);

  return await new Promise<Blob>((resolve, reject) =>
    canvas.toBlob((b) => (b ? resolve(b) : reject(new Error("toBlob failed"))), "image/png"),
  );
}

function roundRect(
  ctx: CanvasRenderingContext2D,
  x: number,
  y: number,
  w: number,
  h: number,
  r: number,
) {
  ctx.beginPath();
  ctx.moveTo(x + r, y);
  ctx.arcTo(x + w, y, x + w, y + h, r);
  ctx.arcTo(x + w, y + h, x, y + h, r);
  ctx.arcTo(x, y + h, x, y, r);
  ctx.arcTo(x, y, x + w, y, r);
  ctx.closePath();
}

function dot(
  ctx: CanvasRenderingContext2D,
  p: { x: number; y: number },
  fill: string,
  stroke: string,
) {
  ctx.beginPath();
  ctx.arc(p.x, p.y, 16, 0, Math.PI * 2);
  ctx.fillStyle = fill;
  ctx.fill();
  ctx.lineWidth = 5;
  ctx.strokeStyle = stroke;
  ctx.stroke();
}

// Share an image: prefer the native share sheet (so it can go straight to an
// Instagram story on mobile), otherwise download the PNG so the user can post it.
export async function shareOrDownloadImage(
  blob: Blob,
  filename: string,
  url: string,
  text: string,
): Promise<"shared" | "downloaded"> {
  const file = new File([blob], filename, { type: "image/png" });
  const nav = navigator as Navigator & {
    canShare?: (data?: ShareData) => boolean;
    share?: (data?: ShareData) => Promise<void>;
  };
  if (nav.canShare && nav.canShare({ files: [file] }) && nav.share) {
    try {
      await nav.share({ files: [file], text, url });
      return "shared";
    } catch {
      /* user cancelled or share failed → fall back to download */
    }
  }
  const objectUrl = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = objectUrl;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  document.body.removeChild(a);
  URL.revokeObjectURL(objectUrl);
  return "downloaded";
}
