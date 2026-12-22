import { describe, expect, test } from "bun:test";
import { makeConfig } from "@/lib/configFixture";
import { biopassConfigSchema } from "../validation";

function calibratedConfig() {
  const config = makeConfig();
  config.methods.face.camera_profiles = [
    {
      camera: "/dev/video0",
      ir_camera: "/dev/video2",
      allow_without_ir: false,
      ir_calibration: {
        rgb_size: [1280, 720],
        ir_size: [340, 340],
        area_ratio: 2.8,
      },
      ir_area_ratio_tolerance: 1.5,
    },
  ];
  return config;
}

describe("IR calibration config", () => {
  test("saving preserves calibration and tolerance without a counter", () => {
    const config = calibratedConfig();
    expect(biopassConfigSchema.parse(config)).toEqual(config);
    const calibration = config.methods.face.camera_profiles[0].ir_calibration;
    if (!calibration) throw new Error("Missing test calibration");
    Object.assign(calibration, { samples: 7 });
    const parsed = biopassConfigSchema.parse(config);
    expect(
      Object.keys(parsed.methods.face.camera_profiles[0].ir_calibration ?? {}),
    ).toEqual(["rgb_size", "ir_size", "area_ratio"]);
  });

  test("invalid tolerances are rejected", () => {
    const config = calibratedConfig();
    for (const tolerance of [0, 4, Number.NaN, Number.POSITIVE_INFINITY]) {
      config.methods.face.camera_profiles[0].ir_area_ratio_tolerance =
        tolerance;
      expect(biopassConfigSchema.safeParse(config).success).toBe(false);
    }
  });
});
