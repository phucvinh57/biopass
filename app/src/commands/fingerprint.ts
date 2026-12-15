import { listen, type UnlistenFn } from "@tauri-apps/api/event";
import { commands } from "@/bindings";

function listEnrolled(username: string) {
  return commands.listEnrolledFingerprints(username);
}

async function enroll(username: string, fingerName: string): Promise<void> {
  await commands.enrollFingerprint(username, fingerName);
}

async function remove(username: string, fingerName: string): Promise<void> {
  await commands.removeFingerprint(username, fingerName);
}

interface EnrollStatus {
  done: boolean;
  /** An fprintd status name, such as "enroll-stage-passed". */
  status: string;
}

function onEnrollStatus(
  cb: (status: EnrollStatus) => void,
): Promise<UnlistenFn> {
  return listen<EnrollStatus>("fingerprint-enroll-status", (event) => {
    cb(event.payload);
  });
}

export const fingerprint = {
  listEnrolled,
  enroll,
  remove,
  onEnrollStatus,
};
