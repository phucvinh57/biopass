import { useCallback, useEffect, useState } from "react";
import { toast } from "sonner";
import type { FaceCaptureResult_Serialize } from "@/bindings";
import { cmd } from "@/commands";
import type { FaceEntry } from "@/types/config";

export function useFaceImages(
  onCapture: (result: FaceCaptureResult_Serialize) => void,
) {
  const [faceImages, setFaceImages] = useState<FaceEntry[]>([]);

  // Stable identity: the effect depends on it, so a new function per render would loop.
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
      const captured = await cmd.face.captureInSession();
      onCapture(captured);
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
