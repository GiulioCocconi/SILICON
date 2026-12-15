import { useSyncExternalStore } from "react";

const subscribe = (update: () => void) => {
  window.addEventListener("silicon-theme-change", update);
  return () => window.removeEventListener("silicon-theme-change", update);
};
const snapshot = () => document.documentElement.classList.contains("dark");

export function ThemeSelect() {
  const isDark = useSyncExternalStore(subscribe, snapshot, () => false);
  const title = isDark ? "Switch to light theme" : "Switch to dark theme";
  return (
    <button
      type="button"
      role="switch"
      aria-checked={isDark}
      aria-label={title}
      title={title}
      className="theme-switch"
      onClick={() => window.dispatchEvent(new CustomEvent("silicon-theme-select", { detail: isDark ? "light" : "dark" }))}
    >
      <span className="theme-switch-check">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">
          {isDark ? <path d="M12 3a6 6 0 0 0 9 9 9 9 0 1 1-9-9Z" /> : <><circle cx="12" cy="12" r="4" /><path d="M12 2v2M12 20v2M4.93 4.93l1.41 1.41M17.66 17.66l1.41 1.41M2 12h2M20 12h2M6.34 17.66l-1.41 1.41M19.07 4.93l-1.41 1.41" /></>}
        </svg>
      </span>
    </button>
  );
}
