import { listen, type UnlistenFn } from "@tauri-apps/api/event";
import { commands } from "@/bindings";
import type {
  AntiSpoofArchitecture,
  Model,
  ModelDownloadProgress,
  ModelTask,
} from "@/types/config";
import { config } from "./config";

function list(task?: ModelTask): Promise<Model[]> {
  return commands.listModels(task ?? null);
}

// Adding, renaming and removing change the user's model list, which is
// saved with the next save on the Configuration page. Adding also installs
// the file for the computer (administrator prompt).
async function addFromUrl(
  name: string,
  task: ModelTask,
  architecture: AntiSpoofArchitecture | null,
  url: string,
): Promise<Model> {
  const model = await commands.addModelFromUrl(name, task, architecture, url);
  config.notifyChanged();
  return model;
}

async function addFromFile(
  name: string,
  task: ModelTask,
  architecture: AntiSpoofArchitecture | null,
  srcPath: string,
): Promise<Model> {
  const model = await commands.addModelFromFile(
    name,
    task,
    architecture,
    srcPath,
  );
  config.notifyChanged();
  return model;
}

async function remove(id: string): Promise<void> {
  await commands.deleteModel(id);
  config.notifyChanged();
}

async function rename(id: string, name: string): Promise<Model> {
  const model = await commands.renameModel(id, name);
  config.notifyChanged();
  return model;
}

function onDownloadProgress(
  cb: (progress: ModelDownloadProgress) => void,
): Promise<UnlistenFn> {
  return listen<ModelDownloadProgress>("model-download-progress", (event) => {
    cb(event.payload);
  });
}

// Downloads the built-in models that are not installed and installs them
// (one administrator prompt). Returns the names it installed.
function installDefaults() {
  return commands.installDefaultModels();
}

function onDefaultsUpdated(cb: () => void): Promise<UnlistenFn> {
  return listen("default-models-updated", () => cb());
}

export const models = {
  list,
  addFromUrl,
  addFromFile,
  remove,
  rename,
  onDownloadProgress,
  installDefaults,
  onDefaultsUpdated,
};
