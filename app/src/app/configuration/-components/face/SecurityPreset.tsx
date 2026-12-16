import { useFormContext, useWatch } from "react-hook-form";
import { Button } from "@/components/ui/button";
import type { BiopassConfig } from "@/types/config";
import { FIELD_UPDATE } from "../fieldUpdate";
import {
  matchPreset,
  type PresetId,
  presetValues,
  SECURITY_PRESETS,
} from "./presets";

const CUSTOM_DESCRIPTION = "Your own values. Change them under Advanced.";

/** Sets the match threshold, anti-spoofing threshold and retries together. */
export function SecurityPreset() {
  const { setValue } = useFormContext<BiopassConfig>();
  const face = useWatch<BiopassConfig, "methods.face">({
    name: "methods.face",
  });
  const current = matchPreset({
    recognitionThreshold: face.recognition.threshold,
    antiSpoofingThreshold: face.anti_spoofing.model.threshold,
    retries: face.retries,
  });

  const apply = (id: PresetId) => {
    const values = presetValues(id);
    setValue(
      "methods.face.recognition.threshold",
      values.recognitionThreshold,
      FIELD_UPDATE,
    );
    setValue(
      "methods.face.anti_spoofing.model.threshold",
      values.antiSpoofingThreshold,
      FIELD_UPDATE,
    );
    setValue("methods.face.retries", values.retries, FIELD_UPDATE);
  };

  const description =
    SECURITY_PRESETS.find((p) => p.id === current)?.description ??
    CUSTOM_DESCRIPTION;

  return (
    <div className="p-4 rounded-lg bg-muted/50 border border-border/50 space-y-3">
      <h4 id="face-security-label" className="font-medium text-sm">
        Security level
      </h4>
      <div
        role="radiogroup"
        aria-labelledby="face-security-label"
        aria-describedby="face-security-description"
        className="inline-flex w-fit rounded-lg bg-muted p-[3px]"
      >
        {SECURITY_PRESETS.map((preset) => (
          <PresetButton
            key={preset.id}
            label={preset.label}
            selected={current === preset.id}
            onClick={() => apply(preset.id)}
          />
        ))}
        <PresetButton label="Custom" selected={current === null} disabled />
      </div>
      <p
        id="face-security-description"
        className="text-xs text-muted-foreground"
      >
        {description}
      </p>
    </div>
  );
}

function PresetButton({
  label,
  selected,
  disabled,
  onClick,
}: {
  label: string;
  selected: boolean;
  disabled?: boolean;
  onClick?: () => void;
}) {
  return (
    <Button
      type="button"
      role="radio"
      aria-checked={selected}
      variant="ghost"
      size="sm"
      // Custom can't be picked: it only shows that the values match no preset.
      disabled={disabled}
      onClick={onClick}
      className={
        selected
          ? "bg-background text-foreground shadow-sm hover:bg-background disabled:opacity-100"
          : "text-foreground/60 hover:text-foreground disabled:opacity-40"
      }
    >
      {label}
    </Button>
  );
}
