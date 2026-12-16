import type { TestLoginResult } from "@/bindings";

export interface TestLoginMessage {
  tone: "success" | "failure" | "neutral";
  text: string;
  /** Extra notes from the helper, e.g. why face login was skipped. */
  notes: string[];
}

const REASONS: Record<string, string> = {
  too_dark: "Too dark — turn on a light or uncover the camera",
  no_face: "No face found — look at the camera",
  camera_unavailable: "Camera is busy or unplugged",
  spoof_rejected: "Rejected by anti-spoofing",
  not_recognized: "Not recognized — try enrolling a face in this lighting",
  timeout: "Ran out of time",
  not_set_up: "Save your settings first",
  no_methods: "Face login is off",
  ignored: "Face login was skipped",
};

/** The line shown under the Test login button. */
export function describeTestLogin(result: TestLoginResult): TestLoginMessage {
  switch (result.outcome) {
    case "success":
      return { tone: "success", text: "Recognized you.", notes: [] };
    case "failure":
      return {
        tone: "failure",
        text: REASONS[result.reason ?? ""] ?? "Login failed",
        notes: result.messages,
      };
    case "ignored":
      return {
        tone: "neutral",
        text: REASONS[result.reason ?? ""] ?? REASONS.ignored,
        notes: result.messages,
      };
    case "unknown":
      return {
        tone: "neutral",
        text: "The test gave no result",
        notes: result.messages,
      };
  }
}
