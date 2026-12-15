/** The finger names fprintd uses. */
export const FINGER_OPTIONS = [
  "left-thumb",
  "left-index-finger",
  "left-middle-finger",
  "left-ring-finger",
  "left-little-finger",
  "right-thumb",
  "right-index-finger",
  "right-middle-finger",
  "right-ring-finger",
  "right-little-finger",
] as const;

/** "left-index-finger" → "left index finger". */
export function fingerLabel(name: string): string {
  return name.replace(/-/g, " ");
}

/** "left-index-finger" → "Left index finger". */
export function capitalizedFingerLabel(name: string): string {
  const label = fingerLabel(name);
  return label.charAt(0).toUpperCase() + label.slice(1);
}
