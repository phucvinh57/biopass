import type { BiopassConfig } from "@/types/config";

type FaceConfig = BiopassConfig["methods"]["face"];

export type AntiSpoofingNotice = "photo-risk" | "ir-only" | null;

/**
 * Whether every camera profile checks an IR camera. A profile without one falls back to another
 * profile's IR camera unless it opted out (see migrateCameraProfiles), so a photo can only pass
 * on a profile that opted out. With no profiles, only the legacy `anti_spoofing.ir_camera` counts.
 */
function usesIrCamera(face: FaceConfig): boolean {
  const legacyIr = face.anti_spoofing.ir_camera || null;
  const profiles = face.camera_profiles ?? [];
  if (profiles.length === 0) return legacyIr !== null;
  const fallbackIr =
    legacyIr ?? profiles.find((p) => p.ir_camera)?.ir_camera ?? null;
  return profiles.every(
    (p) => Boolean(p.ir_camera) || (!p.allow_without_ir && fallbackIr !== null),
  );
}

/**
 * Which anti-spoofing note to show. Nothing while face login or AI anti-spoofing is on:
 * the user is covered, or the note doesn't apply.
 */
export function antiSpoofingNotice(face: FaceConfig): AntiSpoofingNotice {
  if (!face.enable || face.anti_spoofing.enable) return null;
  return usesIrCamera(face) ? "ir-only" : "photo-risk";
}
