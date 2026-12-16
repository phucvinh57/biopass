import { ScanFace } from "lucide-react";
import { useState } from "react";
import { useFormContext } from "react-hook-form";
import { cmd } from "@/commands";
import { Button } from "@/components/ui/button";
import type { BiopassConfig } from "@/types/config";
import { describeTestLogin, type TestLoginMessage } from "./testLoginMessage";
import { stopAllPreviews } from "./usePreviewSession";

const TONE_CLASS: Record<TestLoginMessage["tone"], string> = {
  success: "text-green-600 dark:text-green-400",
  failure: "text-destructive",
  neutral: "text-muted-foreground",
};

/** Tries the saved face login once, the way the login screen would. */
export function TestLoginButton() {
  const {
    formState: { isDirty },
  } = useFormContext<BiopassConfig>();
  const [running, setRunning] = useState(false);
  const [message, setMessage] = useState<TestLoginMessage | null>(null);

  const run = async () => {
    setRunning(true);
    setMessage(null);
    try {
      // The test needs the camera: close the preview here so its page state follows.
      await stopAllPreviews();
      setMessage(describeTestLogin(await cmd.face.testLogin()));
    } catch (err) {
      console.error("Test login failed:", err);
      setMessage({
        tone: "failure",
        text: `Couldn't run the test: ${err}`,
        notes: [],
      });
    } finally {
      setRunning(false);
    }
  };

  return (
    <div className="p-4 rounded-lg bg-muted/50 border border-border/50 space-y-3">
      <div className="flex flex-wrap items-center gap-3">
        <Button
          type="button"
          variant="outline"
          size="sm"
          disabled={running}
          onClick={run}
        >
          <ScanFace className="w-4 h-4" />
          {running ? "Look at the camera…" : "Test login"}
        </Button>
        {isDirty && (
          <span className="text-xs text-amber-600 dark:text-amber-400">
            You have unsaved changes. Save first to test them.
          </span>
        )}
      </div>
      <div aria-live="polite">
        {message && (
          <p className={`text-sm ${TONE_CLASS[message.tone]}`}>
            {message.text}
            {message.notes.map((note) => (
              <span
                key={note}
                className="block text-xs text-muted-foreground mt-1"
              >
                {note}
              </span>
            ))}
          </p>
        )}
      </div>
      <p className="text-xs text-muted-foreground">
        Tests your saved settings, not unsaved changes.
      </p>
    </div>
  );
}
