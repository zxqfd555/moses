// Persist the home-page search form so the user's input survives navigation —
// in particular, pressing Back after a no-results search restores the start
// point, lengths, etc. instead of an empty form. sessionStorage (not local) so
// it's scoped to the browsing session.

import type { Suggestion } from "./types";

export interface SavedForm {
  start: Suggestion | null;
  end: Suggestion | null;
  minKm: number;
  maxKm: number;
  maxRoutes: number;
  maxSeconds: number;
}

const KEY = "hiker.form";

export function loadForm(): Partial<SavedForm> | null {
  try {
    const raw = sessionStorage.getItem(KEY);
    return raw ? (JSON.parse(raw) as Partial<SavedForm>) : null;
  } catch {
    return null;
  }
}

export function saveForm(form: SavedForm): void {
  try {
    sessionStorage.setItem(KEY, JSON.stringify(form));
  } catch {
    /* storage full or unavailable — non-fatal, just lose the prefill */
  }
}
