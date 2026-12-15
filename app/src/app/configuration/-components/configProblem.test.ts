import { describe, expect, test } from "bun:test";
import { makeConfig } from "@/lib/configFixture";
import type { Model } from "@/types/config";
import { configProblem } from "./configProblem";

function model(id: string, installed = true): Model {
  return {
    id,
    name: `Name of ${id}`,
    task: "detection",
    architecture: null,
    sha256: "",
    source: "builtin",
    installed,
  };
}

const all = [
  model("yolov8n-face"),
  model("edgeface-s-gamma-05"),
  model("mobilenetv3-antispoof"),
];
const without = (id: string) => all.filter((m) => m.id !== id);

describe("configProblem", () => {
  test("a complete face setup can be saved", () => {
    expect(configProblem(makeConfig(), all, 1)).toBeNull();
    expect(
      configProblem(makeConfig({ antiSpoofing: true }), all, 3),
    ).toBeNull();
  });

  test("each face model must be a known one", () => {
    expect(configProblem(makeConfig(), without("yolov8n-face"), 1)).toBe(
      "Valid Face Detection model is required",
    );
    expect(configProblem(makeConfig({}, { detection: "" }), all, 1)).toBe(
      "Valid Face Detection model is required",
    );
    expect(configProblem(makeConfig(), without("edgeface-s-gamma-05"), 1)).toBe(
      "Valid Face Recognition model is required",
    );
    expect(
      configProblem(
        makeConfig({ antiSpoofing: true }),
        without("mobilenetv3-antispoof"),
        1,
      ),
    ).toBe("Valid Anti-Spoofing model is required when enabled");
  });

  test("the anti-spoofing model is not checked while it is off", () => {
    expect(
      configProblem(makeConfig(), without("mobilenetv3-antispoof"), 1),
    ).toBeNull();
  });

  test("face login needs a face, unless the faces could not be counted", () => {
    expect(configProblem(makeConfig(), all, 0)).toBe(
      "At least one face sample must be captured before enabling Face method",
    );
    expect(configProblem(makeConfig(), all, null)).toBeNull();
  });

  test("a model that auth would load must be installed", () => {
    const models = [model("yolov8n-face", false), ...without("yolov8n-face")];
    expect(configProblem(makeConfig(), models, 1)).toBe(
      "Model is not installed: Name of yolov8n-face. Install the AI models first.",
    );
  });

  test("nothing is checked while face login is off", () => {
    expect(configProblem(makeConfig({ enable: false }), [], 0)).toBeNull();
  });
});
