import { commands } from "@/bindings";

// Saved faces and the ones captured since the last save (`pending`).
function listImages() {
  return commands.listFaces();
}

async function startPreview(camera?: string | null): Promise<void> {
  await commands.startFacePreview(camera ?? null);
}

async function stopPreview(): Promise<void> {
  await commands.stopFacePreview();
}

// Keeps the captured face in memory until the next save; returns its name.
function captureInSession() {
  return commands.captureFaceInSession();
}

// An unsaved face is forgotten; a saved one is removed by the next save.
async function deleteImage(name: string): Promise<void> {
  await commands.deleteFace(name);
}

// The image as a data: URL.
function image(name: string) {
  return commands.getFaceImage(name);
}

function listVideoDevices() {
  return commands.listVideoDevices();
}
export const face = {
  listImages,
  startPreview,
  stopPreview,
  captureInSession,
  deleteImage,
  image,
  listVideoDevices,
};
