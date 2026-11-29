import { useCallback, useEffect, useState } from "react";
import { toast } from "sonner";
import { cmd } from "@/commands";
import type { FaceEntry } from "@/types/config";

/**
 * The user's faces: the saved ones and the ones captured since the last
 * save (`pending`), loaded on mount. `capture` takes a frame from the
 * running preview session and keeps it in memory; a removed saved face is
 * gone from the list at once and from the store on the next save.
 */
export function useFaceImages() {
  const [faceImages, setFaceImages] = useState<FaceEntry[]>([]);

  // Stable identity: the effect below depends on it, and a new function per
  // render would reload (and re-render) forever.
  const loadFaceImages = useCallback(async () => {
    try {
      const images = await cmd.face.listImages();
      setFaceImages(images);
    } catch (err) {
      console.error("Failed to load face images:", err);
    }
  }, []);

  useEffect(() => {
    loadFaceImages();
  }, [loadFaceImages]);

  async function capture() {
    try {
      await cmd.face.captureInSession();
      toast.success("Face captured. Save to enroll it.");
      await loadFaceImages();
    } catch (err) {
      toast.error(`${err}`);
    }
  }

  async function remove(face: FaceEntry) {
    try {
      await cmd.face.deleteImage(face.name);
      toast.success(
        face.pending ? "Capture discarded" : "Face removed. Save to apply.",
      );
      await loadFaceImages();
    } catch (err) {
      toast.error(`Failed to delete: ${err}`);
    }
  }

  return { faceImages, capture, remove };
}
