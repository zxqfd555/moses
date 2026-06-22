// A text box with an autocomplete dropdown backed by /api/geocode. The user
// types a place ("Saint Remy", "Louvre"); we debounce, fetch suggestions, and let
// them pick one. The chosen suggestion (with coordinates) is reported upward.

import { useEffect, useRef, useState } from "react";
import { geocode } from "../api";
import type { Suggestion } from "../types";

// A small emoji per friendly category, for a production-style icon on each row.
const CATEGORY_EMOJI: Record<string, string> = {
  City: "🏙️",
  Town: "🏙️",
  Village: "🏡",
  Hamlet: "🏡",
  Suburb: "🏘️",
  Neighbourhood: "🏘️",
  Locality: "📍",
  "Train station": "🚉",
  "Train stop": "🚉",
  "Bus stop": "🚌",
  Airport: "✈️",
  Museum: "🏛️",
  Attraction: "📸",
  Viewpoint: "🔭",
  Gallery: "🖼️",
  Castle: "🏰",
  Monument: "🗿",
  Ruins: "🏚️",
  Peak: "⛰️",
  Water: "💧",
  River: "💧",
  Park: "🌳",
  Garden: "🌷",
  Hotel: "🏨",
  Restaurant: "🍽️",
  Cafe: "☕",
  Hospital: "🏥",
  University: "🎓",
  School: "🏫",
  Street: "🛣️",
  Address: "🏠",
};

function categoryEmoji(category: string): string {
  return CATEGORY_EMOJI[category] ?? "📍";
}

interface PlaceInputProps {
  label: string;
  placeholder: string;
  value: Suggestion | null;
  onChange: (s: Suggestion | null) => void;
}

export default function PlaceInput({ label, placeholder, value, onChange }: PlaceInputProps) {
  // `text` is what's shown in the box; it diverges from `value` while typing.
  const [text, setText] = useState(value?.label ?? "");
  const [suggestions, setSuggestions] = useState<Suggestion[]>([]);
  const [open, setOpen] = useState(false);
  const debounceRef = useRef<number | undefined>(undefined);

  // Keep the box text in sync when the parent clears the selection.
  useEffect(() => {
    setText(value?.label ?? "");
  }, [value]);

  function handleType(next: string) {
    setText(next);
    onChange(null); // typing invalidates any previous selection
    window.clearTimeout(debounceRef.current);
    if (next.trim().length < 2) {
      setSuggestions([]);
      return;
    }
    // Debounce so we don't fire a request on every keystroke.
    debounceRef.current = window.setTimeout(async () => {
      const results = await geocode(next.trim());
      setSuggestions(results);
      setOpen(true);
    }, 250);
  }

  function pick(s: Suggestion) {
    onChange(s);
    setText(s.label);
    setOpen(false);
  }

  return (
    <div className="place-input">
      <label>{label}</label>
      <input
        type="text"
        value={text}
        placeholder={placeholder}
        onChange={(e) => handleType(e.target.value)}
        onFocus={() => suggestions.length > 0 && setOpen(true)}
        // Delay closing so a click on a suggestion registers first.
        onBlur={() => window.setTimeout(() => setOpen(false), 150)}
      />
      {open && suggestions.length > 0 && (
        <ul className="suggestions">
          {suggestions.map((s, i) => (
            <li key={i} onMouseDown={() => pick(s)}>
              <span className="suggestion-icon" aria-hidden>
                {categoryEmoji(s.category)}
              </span>
              <span className="suggestion-text">
                <span className="suggestion-name">{s.name || s.label}</span>
                {s.context && <span className="suggestion-context">{s.context}</span>}
              </span>
              {s.category && <span className="suggestion-type">{s.category}</span>}
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}
