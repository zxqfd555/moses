// "Share" button with a small popover: Facebook, Twitter/X, Instagram story
// (composes a route image), and copy-link. Closes on outside click / Escape.

import { useEffect, useRef, useState } from "react";

import {
  composeStoryImage,
  copyToClipboard,
  facebookShareUrl,
  routeShareUrl,
  shareOrDownloadImage,
  twitterShareUrl,
} from "../share";
import type { Route } from "../types";

interface ShareButtonProps {
  token: string;
  index: number;
  route: Route;
  subtitle?: string;
}

export default function ShareButton({ token, index, route, subtitle }: ShareButtonProps) {
  const [open, setOpen] = useState(false);
  const [toast, setToast] = useState("");
  const [busy, setBusy] = useState(false);
  const wrapRef = useRef<HTMLDivElement>(null);

  const url = routeShareUrl(token, index);
  const text = "Check out this walking route 🌲";

  // Close on outside click or Escape.
  useEffect(() => {
    if (!open) return;
    const onDown = (e: MouseEvent) => {
      if (wrapRef.current && !wrapRef.current.contains(e.target as Node)) setOpen(false);
    };
    const onKey = (e: KeyboardEvent) => e.key === "Escape" && setOpen(false);
    document.addEventListener("mousedown", onDown);
    document.addEventListener("keydown", onKey);
    return () => {
      document.removeEventListener("mousedown", onDown);
      document.removeEventListener("keydown", onKey);
    };
  }, [open]);

  function flash(msg: string) {
    setToast(msg);
    window.setTimeout(() => setToast(""), 2200);
  }

  function openPopup(shareUrl: string) {
    window.open(shareUrl, "_blank", "noopener,noreferrer,width=600,height=600");
    setOpen(false);
  }

  async function onCopy() {
    const ok = await copyToClipboard(url);
    flash(ok ? "Link copied" : "Couldn't copy");
    setOpen(false);
  }

  async function onInstagram() {
    setBusy(true);
    try {
      const blob = await composeStoryImage(route, subtitle);
      const how = await shareOrDownloadImage(blob, `hiker-route-${index + 1}.png`, url, text);
      flash(how === "shared" ? "Opening the share sheet…" : "Image saved — post it to your story");
    } catch {
      flash("Couldn't build the image");
    } finally {
      setBusy(false);
      setOpen(false);
    }
  }

  return (
    <div className="share-wrap" ref={wrapRef}>
      <button className="share-btn" onClick={() => setOpen((v) => !v)} aria-haspopup="menu">
        ↗ Share
      </button>
      {open && (
        <div className="share-menu" role="menu">
          <button role="menuitem" onClick={() => openPopup(facebookShareUrl(url))}>
            <span aria-hidden>📘</span> Facebook
          </button>
          <button role="menuitem" onClick={() => openPopup(twitterShareUrl(url, text))}>
            <span aria-hidden>🐦</span> Twitter / X
          </button>
          <button role="menuitem" onClick={onInstagram} disabled={busy}>
            <span aria-hidden>📸</span> {busy ? "Building image…" : "Instagram Stories"}
          </button>
          <button role="menuitem" onClick={onCopy}>
            <span aria-hidden>🔗</span> Copy link
          </button>
        </div>
      )}
      {toast && <div className="share-toast">{toast}</div>}
    </div>
  );
}
