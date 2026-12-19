import { useEffect, useRef, useState } from "react";
import { cmd } from "@/commands";

// The backend has one preview slot, so calls share one queue across mounts. A stop from an unmounted page still runs before the next start.
let chain: Promise<void> = Promise.resolve();

function enqueue(op: () => Promise<void>) {
  const next = chain.then(op);
  chain = next.catch(() => {});
  return next;
}

// Mounted sessions, so another camera user (Test login) can end them first.
const stoppers = new Set<() => void>();

/** Ends every open preview and resolves once the backend slot is free. */
export function stopAllPreviews(): Promise<void> {
  for (const stop of stoppers) stop();
  return enqueue(() => cmd.face.stopPreview());
}

/** One start per (active, camera) state and one stop on leaving it, in order through the shared queue. */
export function usePreviewSession(
  camera: string | null | undefined,
  onStartError: (err: unknown) => void,
  onLeave: () => void,
  irCamera?: string | null,
) {
  const [active, setActive] = useState(false);
  const callbacks = useRef({ onStartError, onLeave });
  callbacks.current = { onStartError, onLeave };

  useEffect(() => {
    const stop = () => setActive(false);
    stoppers.add(stop);
    return () => {
      stoppers.delete(stop);
    };
  }, []);

  useEffect(() => {
    if (!active) return;

    let current = true;
    enqueue(() =>
      current ? cmd.face.startPreview(camera, irCamera) : Promise.resolve(),
    ).catch((err) => {
      if (!current) return;
      setActive(false);
      callbacks.current.onStartError(err);
    });

    return () => {
      current = false;
      callbacks.current.onLeave();
      enqueue(() => cmd.face.stopPreview()).catch((err) =>
        console.error("stopPreview failed:", err),
      );
    };
  }, [active, camera, irCamera]);

  return {
    active,
    start: () => setActive(true),
    stop: () => setActive(false),
  };
}
