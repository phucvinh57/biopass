import { CONFIG_LIMITS } from "@/bindings";

export type PresetId = "relaxed" | "balanced" | "strict";

export interface SecurityValues {
  recognitionThreshold: number;
  antiSpoofingThreshold: number;
  retries: number;
}

export interface SecurityPreset {
  id: PresetId;
  label: string;
  description: string;
  values: SecurityValues;
}

/** Balanced is the app's default config (get_default_config in app/src-tauri/src/config.rs). */
export const SECURITY_PRESETS: readonly SecurityPreset[] = [
  {
    id: "relaxed",
    label: "Relaxed",
    description: "Fewer misses, more tries. Easier to fool.",
    values: {
      recognitionThreshold: 0.45,
      antiSpoofingThreshold: 0.7,
      retries: 7,
    },
  },
  {
    id: "balanced",
    label: "Balanced",
    description: "The default: a good mix of ease and safety.",
    values: {
      recognitionThreshold: 0.5,
      antiSpoofingThreshold: 0.8,
      retries: 5,
    },
  },
  {
    id: "strict",
    label: "Strict",
    description: "Hardest to fool. Expect more failed scans.",
    values: {
      recognitionThreshold: 0.6,
      antiSpoofingThreshold: 0.9,
      retries: 3,
    },
  },
];

/** Thresholds move in steps of 0.05, so this only absorbs float noise. */
const EPSILON = 0.005;

/** The preset whose three values all match, or null for "Custom". */
export function matchPreset(values: SecurityValues): PresetId | null {
  const found = SECURITY_PRESETS.find(
    ({ values: p }) =>
      Math.abs(p.recognitionThreshold - values.recognitionThreshold) <
        EPSILON &&
      Math.abs(p.antiSpoofingThreshold - values.antiSpoofingThreshold) <
        EPSILON &&
      p.retries === values.retries,
  );
  return found?.id ?? null;
}

/** A preset's values, with retries kept inside what the config allows. */
export function presetValues(id: PresetId): SecurityValues {
  const preset = SECURITY_PRESETS.find((p) => p.id === id);
  if (!preset) throw new Error(`Unknown security preset: ${id}`);
  const { min, max } = CONFIG_LIMITS.face_retries;
  return {
    ...preset.values,
    retries: Math.min(max, Math.max(min, preset.values.retries)),
  };
}
