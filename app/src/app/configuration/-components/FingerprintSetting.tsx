import { Trash2 } from "lucide-react";
import { useEffect, useState } from "react";
import { toast } from "sonner";
import { cmd } from "@/commands";
import { Button } from "@/components/ui/button";
import { Label } from "@/components/ui/label";
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from "@/components/ui/select";
import { capitalizedFingerLabel, FINGER_OPTIONS, fingerLabel } from "./fingers";

export function FingerprintSetting() {
  const [enrolledFingers, setEnrolledFingers] = useState<string[]>([]);
  const [selectedFinger, setSelectedFinger] = useState<string>("");
  const [isAdding, setIsAdding] = useState(false);
  const [username, setUsername] = useState<string>("");
  const [loadError, setLoadError] = useState<string | null>(null);

  useEffect(() => {
    let canceled = false;

    const fetchUsername = async () => {
      try {
        const user = await cmd.system.getCurrentUsername();
        if (canceled) return;

        setUsername(user);

        const fingers = await cmd.fingerprint.listEnrolled(user);
        if (!canceled) setEnrolledFingers(fingers);
      } catch (err) {
        console.error("Failed to sync fingerprints:", err);
        if (!canceled) setLoadError(String(err));
      }
    };

    fetchUsername();

    return () => {
      canceled = true;
    };
  }, []);

  const handleAdd = async () => {
    setIsAdding(true);
    const toastId = toast.loading(
      `Enrolling ${fingerLabel(selectedFinger)}... Please touch the sensor.`,
    );

    let scanCount = 0;
    const unlisten = await cmd.fingerprint.onEnrollStatus(({ status }) => {
      if (status === "enroll-stage-passed") {
        scanCount++;
        toast.loading(
          `Enrolling ${fingerLabel(selectedFinger)}... Scan ${scanCount} complete.`,
          { id: toastId },
        );
      }
    });

    try {
      await cmd.fingerprint.enroll(username, selectedFinger);

      toast.success(`${capitalizedFingerLabel(selectedFinger)} enrolled!`, {
        id: toastId,
      });

      setEnrolledFingers((prev) => [...prev, selectedFinger]);
      setSelectedFinger("");
    } catch (err) {
      toast.error(`Enrollment failed: ${err}`, { id: toastId });
    } finally {
      unlisten();
      setIsAdding(false);
    }
  };

  const handleDelete = async (fingerName: string) => {
    try {
      await cmd.fingerprint.remove(username, fingerName);
      toast.success(`${capitalizedFingerLabel(fingerName)} deleted`);

      setEnrolledFingers((prev) => prev.filter((f) => f !== fingerName));
    } catch (err) {
      toast.error(`Delete failed: ${err}`);
    }
  };

  return (
    <div className="grid gap-4">
      <div className="p-4 rounded-lg bg-muted/50 border border-border/50">
        <h4 className="font-medium mb-3 text-sm">Registered Fingers</h4>
        {enrolledFingers.length > 0 ? (
          <div className="grid gap-2">
            {enrolledFingers.map((name) => (
              <div
                key={name}
                className="flex items-center justify-between p-2 bg-background rounded-lg border"
              >
                <div className="flex flex-col">
                  <span className="text-sm font-medium capitalize">
                    {fingerLabel(name)}
                  </span>
                </div>
                <button
                  type="button"
                  onClick={() => handleDelete(name)}
                  className="p-1 rounded hover:bg-destructive/20 text-destructive cursor-pointer transition-colors"
                >
                  <Trash2 className="w-4 h-4" />
                </button>
              </div>
            ))}
          </div>
        ) : loadError ? (
          <p className="text-xs text-destructive">
            Couldn't read registered fingers: {loadError}
          </p>
        ) : (
          <p className="text-xs text-muted-foreground italic">
            No fingers registered yet.
          </p>
        )}
      </div>

      <div className="p-4 rounded-lg bg-muted/50 border border-border/50">
        <h4 className="font-medium mb-3 text-sm">Enroll New Finger</h4>
        <div className="grid gap-3">
          <div className="grid gap-2">
            <Label className="text-xs text-muted-foreground">
              Select Finger
            </Label>
            <Select value={selectedFinger} onValueChange={setSelectedFinger}>
              <SelectTrigger className="h-9">
                <SelectValue placeholder="Select Finger">
                  {selectedFinger && (
                    <span className="capitalize">
                      {fingerLabel(selectedFinger)}
                    </span>
                  )}
                </SelectValue>
              </SelectTrigger>
              <SelectContent>
                {FINGER_OPTIONS.map((f) => (
                  <SelectItem
                    key={f}
                    value={f}
                    className="capitalize"
                    disabled={enrolledFingers.includes(f)}
                  >
                    {fingerLabel(f)}
                  </SelectItem>
                ))}
              </SelectContent>
            </Select>
          </div>

          <Button
            type="button"
            onClick={handleAdd}
            disabled={isAdding || !selectedFinger}
            className="w-full h-9 mt-1"
          >
            {isAdding ? "Enrolling..." : "Enroll Finger"}
          </Button>
        </div>
      </div>
    </div>
  );
}
