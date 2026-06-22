// A calm, reassuring full-card error panel. Every page that talks to the backend
// renders this instead of a raw error string, so a timeout or a 500 reads as
// "something broke, we're already fixing it" rather than a stack trace.

import { useNavigate } from "react-router-dom";

import { friendlyError } from "../api";

interface ErrorNoticeProps {
  error: unknown;
  // Optional retry handler; when given, a "Try again" button calls it.
  onRetry?: () => void;
  // Where the "Back home" button goes (defaults to "/").
  homeTo?: string;
}

export default function ErrorNotice({ error, onRetry, homeTo = "/" }: ErrorNoticeProps) {
  const navigate = useNavigate();
  const { title, body } = friendlyError(error);

  return (
    <div className="error-notice">
      <div className="error-emoji" aria-hidden>
        🛠️
      </div>
      <h2>{title}</h2>
      <p>{body}</p>
      <div className="error-actions">
        {onRetry && (
          <button className="primary" onClick={onRetry}>
            Try again
          </button>
        )}
        <button className="secondary" onClick={() => navigate(homeTo)}>
          Back home
        </button>
      </div>
    </div>
  );
}
