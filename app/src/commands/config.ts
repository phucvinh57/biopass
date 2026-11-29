import { commands } from "@/bindings";
import type { BiopassConfig, StoreView } from "@/types/config";

const CHANGED_EVENT = "biopass-store-changed";

// The saved settings (defaults when nothing is saved) and the store's state.
function load(): Promise<StoreView> {
  return commands.loadStore();
}

// Saves the settings with every unsaved face and model change: one password
// prompt. `generation` is the one `load` gave. Rejects with SAVE_CANCELLED
// or SAVE_CONFLICT (from @/bindings) in those cases.
async function save(config: BiopassConfig, generation: number): Promise<void> {
  await commands.saveStore({ config, generation });
  notifyChanged();
}

// Forgets unsaved faces and model list changes.
async function discardPending(): Promise<boolean> {
  const had = await commands.discardPending();
  if (had) notifyChanged();
  return had;
}

// Tells the rest of the window that saved or unsaved data changed.
function notifyChanged() {
  window.dispatchEvent(new Event(CHANGED_EVENT));
}

function onChanged(cb: () => void): () => void {
  window.addEventListener(CHANGED_EVENT, cb);
  return () => window.removeEventListener(CHANGED_EVENT, cb);
}

export const config = {
  load,
  save,
  discardPending,
  notifyChanged,
  onChanged,
};
