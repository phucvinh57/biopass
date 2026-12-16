import { expect, test } from "bun:test";
import { capitalizedFingerLabel, FINGER_OPTIONS, fingerLabel } from "./fingers";

test("finger names read as words", () => {
  expect(fingerLabel("left-index-finger")).toBe("left index finger");
  expect(fingerLabel("right-thumb")).toBe("right thumb");
  expect(capitalizedFingerLabel("left-index-finger")).toBe("Left index finger");
  expect(capitalizedFingerLabel("")).toBe("");
});

test("ten fingers, left hand first", () => {
  expect(FINGER_OPTIONS.length).toBe(10);
  expect(FINGER_OPTIONS[0]).toBe("left-thumb");
  expect(FINGER_OPTIONS[9]).toBe("right-little-finger");
});
