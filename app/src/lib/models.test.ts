import { describe, expect, test } from "bun:test";
import { makeConfig } from "./configFixture";
import { referencedModelIds } from "./models";

const all = ["yolov8n-face", "edgeface-s-gamma-05", "mobilenetv3-antispoof"];
const used = { includeDisabled: false };
const named = { includeDisabled: true };

describe("referencedModelIds", () => {
  test("default config: anti-spoofing is off, so only detection and recognition load", () => {
    expect(referencedModelIds(makeConfig(), used)).toEqual(all.slice(0, 2));
    expect(referencedModelIds(makeConfig(), named)).toEqual(all);
  });

  test("anti-spoofing on loads its model too", () => {
    const config = makeConfig({ antiSpoofing: true });
    expect(referencedModelIds(config, used)).toEqual(all);
  });

  test("face off loads nothing, but every id still counts as named", () => {
    for (const antiSpoofing of [false, true]) {
      const config = makeConfig({ enable: false, antiSpoofing });
      expect(referencedModelIds(config, used)).toEqual([]);
      expect(referencedModelIds(config, named)).toEqual(all);
    }
  });

  test("empty ids are dropped and repeats kept once, in config order", () => {
    const config = makeConfig(
      { antiSpoofing: true },
      { detection: "", recognition: "m", antiSpoofing: "m" },
    );
    expect(referencedModelIds(config, used)).toEqual(["m"]);
    expect(referencedModelIds(config, named)).toEqual(["m"]);
  });
});
