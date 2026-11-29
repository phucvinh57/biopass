import { listen, type UnlistenFn } from "@tauri-apps/api/event";
import { Camera, Circle, Square, Trash2 } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { useWatch } from "react-hook-form";
import { toast } from "sonner";
import { cmd } from "@/commands";
import { Button } from "@/components/ui/button";
import type { BiopassConfig, VideoDeviceInfo } from "@/types/config";
import { activeCameraProfile } from "./selectValue";
import { useFaceImages } from "./useFaceImages";
import { usePreviewSession } from "./usePreviewSession";

interface Props {
  videoDevices: VideoDeviceInfo[];
}

/** Payload of the backend's `face-preview-frame` event. */
interface PreviewFrame {
  /** Base64 JPEG. */
  jpeg: string;
  width: number;
  height: number;
  /** `[x1, y1, x2, y2]` in frame pixels, largest first. */
  faces: [number, number, number, number][];
}

type FrameFaces = Omit<PreviewFrame, "jpeg">;

/** Calls `onFrame` for each preview frame while mounted. */
function usePreviewFrames(onFrame: (frame: PreviewFrame) => void) {
  const callback = useRef(onFrame);
  callback.current = onFrame;

  useEffect(() => {
    let unlisten: UnlistenFn | undefined;
    let cancelled = false;

    listen<PreviewFrame>("face-preview-frame", (event) =>
      callback.current(event.payload),
    ).then((u) => {
      if (cancelled) {
        u();
      } else {
        unlisten = u;
      }
    });

    return () => {
      cancelled = true;
      unlisten?.();
    };
  }, []);
}

/**
 * Shows each preview frame: the JPEG goes straight into `target` and the face
 * boxes are drawn over it, so only this overlay re-renders per frame. `slice`
 * scales the boxes the same way `object-cover` scales the image under them.
 * The first (largest) box is the face Capture takes.
 */
function PreviewOverlay({
  target,
}: {
  target: React.RefObject<HTMLImageElement | null>;
}) {
  const [frame, setFrame] = useState<FrameFaces | null>(null);
  usePreviewFrames(({ jpeg, width, height, faces }) => {
    if (target.current) {
      target.current.src = `data:image/jpeg;base64,${jpeg}`;
    }
    // Skip the re-render while nothing changes, e.g. no face in view.
    setFrame((prev) =>
      prev &&
      prev.width === width &&
      prev.height === height &&
      JSON.stringify(prev.faces) === JSON.stringify(faces)
        ? prev
        : { width, height, faces },
    );
  });

  if (!frame) return null;
  const { width, height, faces } = frame;
  if (width === 0 || height === 0 || faces.length === 0) return null;
  return (
    <svg
      className="absolute inset-0 w-full h-full pointer-events-none"
      viewBox={`0 0 ${width} ${height}`}
      preserveAspectRatio="xMidYMid slice"
      aria-hidden="true"
    >
      {faces.map(([x1, y1, x2, y2], i) => (
        <rect
          // Ordered largest first, and the style depends on the position.
          key={i}
          x={x1}
          y={y1}
          width={x2 - x1}
          height={y2 - y1}
          rx={8}
          fill="none"
          strokeWidth={3}
          vectorEffect="non-scaling-stroke"
          className={i === 0 ? "stroke-emerald-400" : "stroke-white/60"}
        />
      ))}
    </svg>
  );
}

/** A face image, loaded from the store or from memory (not yet saved). */
function FaceThumbnail({ name }: { name: string }) {
  const [src, setSrc] = useState<string | null>(null);

  useEffect(() => {
    let cancelled = false;
    cmd.face
      .image(name)
      .then((url) => {
        if (!cancelled) setSrc(url);
      })
      .catch((err) => console.error(`Failed to load face ${name}:`, err));
    return () => {
      cancelled = true;
    };
  }, [name]);

  if (!src) return null;
  return (
    <img src={src} alt="Captured face" className="w-full h-full object-cover" />
  );
}

export function FaceCapture({ videoDevices }: Props) {
  const previewRef = useRef<HTMLImageElement>(null);
  const cameraProfiles = useWatch<
    BiopassConfig,
    "methods.face.camera_profiles"
  >({
    name: "methods.face.camera_profiles",
  });
  // Preview the camera auth would pick, so enrolment matches the sensor.
  const { camera } = activeCameraProfile(cameraProfiles ?? [], videoDevices);
  const {
    active: capturing,
    start: startCamera,
    stop: stopCamera,
  } = usePreviewSession(
    camera,
    (err) => {
      toast.error(`Failed to start camera: ${err}`);
      console.error(err);
    },
    // Drop the last frame so a failed start or camera switch doesn't show it.
    () => previewRef.current?.removeAttribute("src"),
  );
  const {
    faceImages,
    capture: capturePhoto,
    remove: deleteFace,
  } = useFaceImages();

  return (
    <div className="p-4 rounded-lg bg-muted/50 border border-border/50">
      <h4 className="font-medium mb-3 flex items-center gap-2">
        <Camera className="w-4 h-4" />
        Face Capture
      </h4>

      <div className="grid gap-4">
        <div className="relative aspect-video bg-black rounded-lg overflow-hidden">
          <img
            ref={previewRef}
            alt="Camera preview"
            className={`w-full h-full object-cover ${capturing ? "" : "hidden"}`}
          />
          {/* Remounted per camera so a switch drops the old boxes. */}
          {capturing && (
            <PreviewOverlay key={camera ?? ""} target={previewRef} />
          )}
          {!capturing && (
            <div className="absolute inset-0 flex items-center justify-center text-muted-foreground">
              <Camera className="w-12 h-12 opacity-50" />
            </div>
          )}
        </div>

        <div className="flex gap-2">
          {!capturing ? (
            <Button type="button" onClick={startCamera} className="flex-1">
              <Camera className="w-4 h-4 mr-2" />
              Start Camera
            </Button>
          ) : (
            <>
              <Button type="button" onClick={capturePhoto} className="flex-1">
                <Circle className="w-4 h-4 mr-2" />
                Capture
              </Button>
              <Button type="button" variant="outline" onClick={stopCamera}>
                <Square className="w-4 h-4 mr-2" />
                Stop
              </Button>
            </>
          )}
        </div>

        {capturing && (
          <p className="text-[10px] text-muted-foreground">
            Native preview via openpnp-capture (works cross-distro).
          </p>
        )}

        {faceImages.length > 0 && (
          <div>
            <p className="text-sm text-muted-foreground mb-2">
              Faces ({faceImages.length})
            </p>
            <div className="grid grid-cols-4 gap-2">
              {faceImages.map((face) => (
                <div key={face.name} className="relative group">
                  <div className="aspect-square bg-muted rounded-lg overflow-hidden">
                    <FaceThumbnail name={face.name} />
                  </div>
                  {face.pending && (
                    <span className="absolute bottom-1 left-1 rounded bg-amber-500/90 px-1 text-[10px] font-medium text-white">
                      Unsaved
                    </span>
                  )}
                  <button
                    type="button"
                    onClick={() => deleteFace(face)}
                    className="absolute top-1 right-1 p-1 rounded bg-destructive/80 text-destructive-foreground cursor-pointer"
                  >
                    <Trash2 className="w-3 h-3 text-white" />
                  </button>
                </div>
              ))}
            </div>
          </div>
        )}
      </div>
    </div>
  );
}
