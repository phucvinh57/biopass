import { referencedModelIds } from "@/lib/models";
import type { BiopassConfig, Model } from "@/types/config";

/** Why this config can't be saved, or null. `faceCount` is null when the faces couldn't be counted. */
export function configProblem(
  config: BiopassConfig,
  models: readonly Model[],
  faceCount: number | null,
): string | null {
  const modelsById = new Map(models.map((m) => [m.id, m]));
  const face = config.methods.face;
  const known = (id: string) => Boolean(id) && modelsById.has(id);

  if (face.enable) {
    if (!known(face.detection.model_id)) {
      return "Valid Face Detection model is required";
    }
    if (!known(face.recognition.model_id)) {
      return "Valid Face Recognition model is required";
    }
    if (
      face.anti_spoofing.enable &&
      !known(face.anti_spoofing.model.model_id)
    ) {
      return "Valid Anti-Spoofing model is required when enabled";
    }
    if (faceCount === 0) {
      return "At least one face sample must be captured before enabling Face method";
    }
  }

  // Only models auth would load: a missing model under a disabled method must not block saving.
  for (const modelId of referencedModelIds(config, {
    includeDisabled: false,
  })) {
    const model = modelsById.get(modelId);
    if (model && !model.installed) {
      return `Model is not installed: ${model.name}. Install the AI models first.`;
    }
  }
  return null;
}
