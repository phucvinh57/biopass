import { useEffect } from "react";

/** Ctrl+S (or ⌘S) saves, in place of the webview's own "save page". */
export function useSaveShortcut(save: () => unknown) {
  useEffect(() => {
    function handleSaveShortcut(event: KeyboardEvent) {
      if (
        !(event.ctrlKey || event.metaKey) ||
        event.key.toLowerCase() !== "s"
      ) {
        return;
      }

      event.preventDefault();
      void save();
    }

    window.addEventListener("keydown", handleSaveShortcut);

    return () => {
      window.removeEventListener("keydown", handleSaveShortcut);
    };
  }, [save]);
}
