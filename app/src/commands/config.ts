import { commands } from "@/bindings";
import type { BiopassConfig, StoreView } from "@/types/config";

const CHANGED_EVENT = "biopass-store-changed";

function load(): Promise<StoreView> {
  return commands.loadStore();
}

// Rejects with SAVE_CANCELLED or SAVE_CONFLICT (from @/bindings).
async function save(config: BiopassConfig, generation: number): Promise<void> {
  await commands.saveStore({ config, generation });
  notifyChanged();
}

async function discardPending(): Promise<boolean> {
  const had = await commands.discardPending();
  if (had) notifyChanged();
  return had;
}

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
