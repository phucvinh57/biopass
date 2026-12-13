import type { BiopassConfig } from "@/types/config";

/** `includeDisabled: true` for delete protection (mirrors `is_model_referenced` in src-tauri/src/models.rs), false for the models auth would load. */
export function referencedModelIds(
  config: BiopassConfig,
  { includeDisabled }: { includeDisabled: boolean },
): string[] {
  const face = config.methods.face;
  const ids: string[] = [];
  if (includeDisabled || face.enable) {
    ids.push(face.detection.model_id, face.recognition.model_id);
    if (includeDisabled || face.anti_spoofing.enable) {
      ids.push(face.anti_spoofing.model.model_id);
    }
  }
  return [...new Set(ids.filter((id) => id !== ""))];
}
