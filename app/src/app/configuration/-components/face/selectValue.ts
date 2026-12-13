import type { BiopassConfig, VideoDeviceInfo } from "@/types/config";

export const DISABLED_OPTION = "__disabled__";

/** Shows `unavailableOption` when the selected value is missing from `options`, instead of a blank. */
export function selectValueFor(
  selected: string | null,
  options: readonly string[],
  unavailableOption: string,
): string {
  if (selected === null) return DISABLED_OPTION;
  return options.includes(selected) ? selected : unavailableOption;
}

/** Maps a legacy /dev/videoN (or /dev/v4l link) to the listed device that has it in `aliases`. */
export function devicePathFor(
  selected: string | null,
  devices: readonly VideoDeviceInfo[],
): string | null {
  if (selected === null) return null;
  const device = devices.find(
    (d) => d.path === selected || d.aliases.includes(selected),
  );
  return device ? device.path : selected;
}

type FaceConfig = BiopassConfig["methods"]["face"];
type CameraProfile = FaceConfig["camera_profiles"][number];

/** Moves pre-profile camera settings into profiles, picking the same cameras as auth (pickCameraProfile, auth/core/camera_profile.h). */
export function migrateCameraProfiles(config: BiopassConfig): BiopassConfig {
  const face = config.methods.face;
  const camera = face.camera || null;
  const legacyIr = face.anti_spoofing.ir_camera || null;
  let profiles = face.camera_profiles;
  if (profiles.length === 0) {
    if (camera || legacyIr) {
      profiles = [{ camera, ir_camera: legacyIr, allow_without_ir: false }];
    }
  } else {
    const fallbackIr =
      legacyIr ?? profiles.find((p) => p.ir_camera)?.ir_camera ?? null;
    if (fallbackIr) {
      profiles = profiles.map((p) =>
        hasIrChoice(p) ? p : { ...p, ir_camera: fallbackIr },
      );
    }
  }
  return {
    ...config,
    methods: {
      ...config.methods,
      face: {
        ...face,
        camera: null,
        camera_profiles: profiles,
        anti_spoofing: { ...face.anti_spoofing, ir_camera: null },
      },
    },
  };
}

function isListed(path: string, devices: readonly VideoDeviceInfo[]) {
  return devices.some((d) => d.path === path || d.aliases.includes(path));
}

/** Without a choice auth falls back to another profile's IR camera, which the UI doesn't offer. */
export function hasIrChoice(profile: CameraProfile): boolean {
  return Boolean(profile.ir_camera) || profile.allow_without_ir;
}

/** Mirrors pickCameraProfile (auth/core/camera_profile.h), with the device list in place of stat(). */
export function activeCameraProfile(
  profiles: readonly CameraProfile[],
  devices: readonly VideoDeviceInfo[],
): { camera: string | null; ir_camera: string | null } {
  const fallbackIr = profiles.find((p) => p.ir_camera)?.ir_camera ?? null;
  for (const profile of profiles) {
    if (profile.camera && !isListed(profile.camera, devices)) continue;
    return {
      camera: profile.camera || null,
      ir_camera:
        profile.ir_camera || (profile.allow_without_ir ? null : fallbackIr),
    };
  }
  return { camera: null, ir_camera: fallbackIr };
}

const RAW_NODE = /^\/dev\/video\d+$/;

/** Pins legacy /dev/videoN values to the stable path of the device holding that number now. */
export function withStablePaths(
  config: BiopassConfig,
  devices: readonly VideoDeviceInfo[],
): BiopassConfig {
  const stable = (saved: string | null) => {
    if (!saved || !RAW_NODE.test(saved)) return saved;
    return devices.find((d) => d.node === saved)?.path ?? saved;
  };
  const face = config.methods.face;
  return {
    ...config,
    methods: {
      ...config.methods,
      face: {
        ...face,
        camera_profiles: face.camera_profiles.map((p) => ({
          ...p,
          camera: stable(p.camera),
          ir_camera: stable(p.ir_camera),
        })),
      },
    },
  };
}
