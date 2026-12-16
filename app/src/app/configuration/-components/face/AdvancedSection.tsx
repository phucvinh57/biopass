import { ChevronDown } from "lucide-react";
import { useState } from "react";
import { useFormContext, useWatch } from "react-hook-form";
import { CONFIG_LIMITS } from "@/bindings";
import type { BiopassConfig } from "@/types/config";
import { FIELD_UPDATE } from "../fieldUpdate";
import { Threshold } from "../methods/shared/Threshold";
import { NumberField } from "../NumberField";

/** Raw numbers behind the security level. Collapsed, unless one of them has an error to show. */
export function AdvancedSection() {
  const {
    formState: { errors },
    setValue,
  } = useFormContext<BiopassConfig>();
  const face = useWatch<BiopassConfig, "methods.face">({
    name: "methods.face",
  });
  const [open, setOpen] = useState(false);

  const faceErrors = errors.methods?.face;
  const hasError = Boolean(
    faceErrors?.retries ||
      faceErrors?.retry_delay ||
      faceErrors?.detection?.threshold ||
      faceErrors?.recognition?.threshold ||
      faceErrors?.anti_spoofing?.model?.threshold,
  );
  const thresholdErrors = [
    faceErrors?.detection?.threshold?.message,
    faceErrors?.recognition?.threshold?.message,
    faceErrors?.anti_spoofing?.model?.threshold?.message,
  ].filter((message): message is string => Boolean(message));
  // An error can't be fixed in a closed section.
  const expanded = open || hasError;

  return (
    <div className="rounded-lg bg-muted/50 border border-border/50">
      <button
        type="button"
        aria-expanded={expanded}
        aria-controls="face-advanced"
        onClick={() => setOpen(!expanded)}
        className="flex w-full cursor-pointer items-center justify-between rounded-lg p-4 text-left text-sm font-medium outline-none focus-visible:ring-[3px] focus-visible:ring-ring/50"
      >
        Advanced
        <ChevronDown
          className={`h-4 w-4 text-muted-foreground transition-transform ${expanded ? "rotate-180" : ""}`}
        />
      </button>
      {expanded && (
        <div id="face-advanced" className="grid gap-6 px-4 pb-4">
          <div className="grid grid-cols-2 gap-6">
            <NumberField
              name="methods.face.retries"
              id="face-max-retries"
              label="Max Retries"
              min={CONFIG_LIMITS.face_retries.min}
              max={CONFIG_LIMITS.face_retries.max}
            />
            <NumberField
              name="methods.face.retry_delay"
              id="face-retry-delay"
              label="Retry Delay (ms)"
              min={CONFIG_LIMITS.retry_delay_ms.min}
              max={CONFIG_LIMITS.retry_delay_ms.max}
            />
          </div>
          <div className="grid grid-cols-2 gap-6">
            <Threshold
              label="Detection Threshold"
              value={face.detection.threshold}
              onChange={(threshold) =>
                setValue(
                  "methods.face.detection.threshold",
                  threshold,
                  FIELD_UPDATE,
                )
              }
            />
            <Threshold
              label="Recognition Threshold"
              value={face.recognition.threshold}
              onChange={(threshold) =>
                setValue(
                  "methods.face.recognition.threshold",
                  threshold,
                  FIELD_UPDATE,
                )
              }
            />
            {face.anti_spoofing.enable && (
              <Threshold
                label="Anti-Spoofing Threshold"
                value={face.anti_spoofing.model.threshold}
                onChange={(threshold) =>
                  setValue(
                    "methods.face.anti_spoofing.model.threshold",
                    threshold,
                    FIELD_UPDATE,
                  )
                }
              />
            )}
          </div>
          {thresholdErrors.map((message) => (
            <p key={message} className="text-xs text-destructive">
              {message}
            </p>
          ))}
        </div>
      )}
    </div>
  );
}
