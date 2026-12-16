import { describe, expect, test } from "bun:test";
import { CONFIG_LIMITS } from "@/bindings";
import { makeConfig } from "@/lib/configFixture";
import { matchPreset, presetValues, SECURITY_PRESETS } from "./presets";

describe("presets", () => {
  test("have the documented values", () => {
    expect(presetValues("relaxed")).toEqual({
      recognitionThreshold: 0.45,
      antiSpoofingThreshold: 0.7,
      retries: 7,
    });
    expect(presetValues("balanced")).toEqual({
      recognitionThreshold: 0.5,
      antiSpoofingThreshold: 0.8,
      retries: 5,
    });
    expect(presetValues("strict")).toEqual({
      recognitionThreshold: 0.6,
      antiSpoofingThreshold: 0.9,
      retries: 3,
    });
  });

  test("balanced matches the default config", () => {
    const face = makeConfig().methods.face;
    expect(
      matchPreset({
        recognitionThreshold: face.recognition.threshold,
        antiSpoofingThreshold: face.anti_spoofing.model.threshold,
        retries: face.retries,
      }),
    ).toBe("balanced");
  });

  test("every preset matches itself and stays within the limits", () => {
    for (const { id } of SECURITY_PRESETS) {
      const values = presetValues(id);
      expect(matchPreset(values)).toBe(id);
      const { min, max } = CONFIG_LIMITS.face_retries;
      expect(values.retries >= min && values.retries <= max).toBe(true);
    }
  });
});

describe("matchPreset", () => {
  const strict = presetValues("strict");

  test("ignores float noise", () => {
    expect(
      matchPreset({ ...strict, recognitionThreshold: 0.6000000000000001 }),
    ).toBe("strict");
    expect(
      matchPreset({ ...strict, antiSpoofingThreshold: 0.8999999999999999 }),
    ).toBe("strict");
  });

  test("any value off a preset is Custom", () => {
    expect(matchPreset({ ...strict, recognitionThreshold: 0.55 })).toBeNull();
    expect(matchPreset({ ...strict, antiSpoofingThreshold: 0.85 })).toBeNull();
    expect(matchPreset({ ...strict, retries: 4 })).toBeNull();
  });
});
