import { getCurrentWindow } from "@tauri-apps/api/window";
import { useTheme } from "next-themes";
import { useEffect } from "react";

export const APPEARANCES = ["light", "dark", "system"] as const;
export type Appearance = (typeof APPEARANCES)[number];

/**
 * The theme is the webview's own setting: next-themes keeps the user's
 * choice in localStorage, so picking one needs no password and writes no
 * Biopass file. (Biopass 1.x kept it in config.yaml.)
 */
export function useThemeSync() {
  const { theme, setTheme } = useTheme();

  useEffect(() => {
    // Follow the OS theme through Tauri (more reliable on Linux).
    if (theme !== "system") return;
    const window = getCurrentWindow();
    const apply = (osTheme: string | null) => {
      if (osTheme)
        document.documentElement.classList.toggle("dark", osTheme === "dark");
    };

    window
      .theme()
      .then(apply)
      .catch((err) => console.error("Failed to read OS theme:", err));
    const unlisten = window.onThemeChanged(({ payload }) => apply(payload));
    return () => {
      unlisten.then((fn) => fn());
    };
  }, [theme]);

  const chooseTheme: (appearance: Appearance) => void = setTheme;
  return { theme, chooseTheme };
}
