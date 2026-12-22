import { listen, type UnlistenFn } from "@tauri-apps/api/event";
import { commands } from "@/bindings";

function listImages() {
  return commands.listFaces();
}

async function startPreview(
  camera?: string | null,
  irCamera?: string | null,
): Promise<void> {
  await commands.startFacePreview(camera ?? null, irCamera ?? null);
}

async function stopPreview(): Promise<void> {
  await commands.stopFacePreview();
}

// Held in memory until the next save.
function captureInSession() {
  return commands.captureFaceInSession();
}

// A saved face is only removed by the next save.
async function deleteImage(name: string): Promise<void> {
  await commands.deleteFace(name);
}

function image(name: string) {
  return commands.getFaceImage(name);
}

// Tries the saved face login once. Stops a running preview first.
function testLogin() {
  return commands.testFaceLogin();
}

function listVideoDevices() {
  return commands.listVideoDevices();
}
export interface PreviewFrame {
  jpeg: string;
  width: number;
  height: number;
  /** `[x1, y1, x2, y2]` in frame pixels, largest first. */
  faces: [number, number, number, number][];
}

function onPreviewFrame(
  cb: (frame: PreviewFrame) => void,
): Promise<UnlistenFn> {
  return listen<PreviewFrame>("face-preview-frame", (event) => {
    cb(event.payload);
  });
}

export const face = {
  listImages,
  startPreview,
  stopPreview,
  captureInSession,
  testLogin,
  deleteImage,
  image,
  listVideoDevices,
  onPreviewFrame,
};
