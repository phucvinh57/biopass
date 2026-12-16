import { describe, expect, test } from "bun:test";
import { makeConfig } from "@/lib/configFixture";
import type { BiopassConfig } from "@/types/config";
import { antiSpoofingNotice } from "./antiSpoofingNotice";

type FaceConfig = BiopassConfig["methods"]["face"];

function face(
  patch: {
    enable?: boolean;
    ai?: boolean;
    legacyIr?: string | null;
    profiles?: FaceConfig["camera_profiles"];
  } = {},
): FaceConfig {
  const config = makeConfig({
    enable: patch.enable,
    antiSpoofing: patch.ai,
  }).methods.face;
  config.anti_spoofing.ir_camera = patch.legacyIr ?? null;
  config.camera_profiles = patch.profiles ?? [];
  return config;
}

const profile = (
  ir_camera: string | null,
  allow_without_ir = false,
): FaceConfig["camera_profiles"][number] => ({
  camera: "/dev/video0",
  ir_camera,
  allow_without_ir,
});

describe("antiSpoofingNotice", () => {
  test("warns when nothing checks that the face is real", () => {
    expect(antiSpoofingNotice(face())).toBe("photo-risk");
    expect(antiSpoofingNotice(face({ legacyIr: "" }))).toBe("photo-risk");
    expect(antiSpoofingNotice(face({ profiles: [profile(null, true)] }))).toBe(
      "photo-risk",
    );
  });

  test("notes the limit of an IR camera on its own", () => {
    expect(antiSpoofingNotice(face({ legacyIr: "/dev/video2" }))).toBe(
      "ir-only",
    );
    expect(
      antiSpoofingNotice(face({ profiles: [profile("/dev/video2")] })),
    ).toBe("ir-only");
  });

  test("a profile that opted out of IR keeps the warning", () => {
    expect(
      antiSpoofingNotice(
        face({ profiles: [profile("/dev/video2"), profile(null, true)] }),
      ),
    ).toBe("photo-risk");
  });

  test("a profile without a choice falls back to another profile's IR camera", () => {
    expect(
      antiSpoofingNotice(
        face({ profiles: [profile("/dev/video2"), profile(null)] }),
      ),
    ).toBe("ir-only");
  });

  test("shows nothing with AI anti-spoofing on or face login off", () => {
    expect(antiSpoofingNotice(face({ ai: true }))).toBeNull();
    expect(
      antiSpoofingNotice(face({ ai: true, legacyIr: "/dev/video2" })),
    ).toBeNull();
    expect(antiSpoofingNotice(face({ enable: false }))).toBeNull();
  });
});
