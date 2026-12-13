import { commands } from "@/bindings";

function listImages() {
  return commands.listFaces();
}

async function startPreview(camera?: string | null): Promise<void> {
  await commands.startFacePreview(camera ?? null);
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
