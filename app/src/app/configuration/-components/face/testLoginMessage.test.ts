import { describe, expect, test } from "bun:test";
import type { TestLoginResult } from "@/bindings";
import { describeTestLogin } from "./testLoginMessage";

const result = (patch: Partial<TestLoginResult>): TestLoginResult => ({
  outcome: "failure",
  reason: null,
  messages: [],
  ...patch,
});

describe("describeTestLogin", () => {
  test("success", () => {
    expect(describeTestLogin(result({ outcome: "success" }))).toEqual({
      tone: "success",
      text: "Recognized you.",
      notes: [],
    });
  });

  test("each failure reason has its own plain text", () => {
    const expected: Record<string, string> = {
      too_dark: "Too dark — turn on a light or uncover the camera",
      no_face: "No face found — look at the camera",
      camera_unavailable: "Camera is busy or unplugged",
      spoof_rejected: "Rejected by anti-spoofing",
      not_recognized: "Not recognized — try enrolling a face in this lighting",
      timeout: "Ran out of time",
    };
    for (const [reason, text] of Object.entries(expected)) {
      const m = describeTestLogin(result({ reason }));
      expect(m.tone).toBe("failure");
      expect(m.text).toBe(text);
    }
  });

  test("a failure without a known reason is generic", () => {
    expect(describeTestLogin(result({ reason: "failed" })).text).toBe(
      "Login failed",
    );
    expect(describeTestLogin(result({ reason: "from_the_future" })).text).toBe(
      "Login failed",
    );
    expect(describeTestLogin(result({})).text).toBe("Login failed");
  });

  test("skipped runs say why and keep the helper's notes", () => {
    const text = (reason: string | null) =>
      describeTestLogin(result({ outcome: "ignored", reason })).text;
    expect(text("not_set_up")).toBe("Save your settings first");
    expect(text("no_methods")).toBe("Face login is off");
    expect(text("ignored")).toBe("Face login was skipped");
    expect(text(null)).toBe("Face login was skipped");

    const m = describeTestLogin(
      result({
        outcome: "ignored",
        reason: "ignored",
        messages: ["Face login is off in remote sessions"],
      }),
    );
    expect(m.tone).toBe("neutral");
    expect(m.notes).toEqual(["Face login is off in remote sessions"]);
  });

  test("no result is neutral", () => {
    const m = describeTestLogin(result({ outcome: "unknown" }));
    expect(m.tone).toBe("neutral");
    expect(m.text).toBe("The test gave no result");
  });
});
