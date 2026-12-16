import { AlertTriangle, Info } from "lucide-react";
import { useFormContext, useWatch } from "react-hook-form";
import { Label } from "@/components/ui/label";
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from "@/components/ui/select";
import type { BiopassConfig, Model } from "@/types/config";
import { FIELD_UPDATE } from "../fieldUpdate";
import { ModelOptionLabel } from "../methods/shared/ModelSelect";
import { antiSpoofingNotice } from "./antiSpoofingNotice";
import { DISABLED_OPTION, selectValueFor } from "./selectValue";

const UNAVAILABLE_AI_MODEL_OPTION = "__unavailable_ai_model__";

interface Props {
  antiSpoofModels: Model[];
}

export function AntiSpoofingSection({ antiSpoofModels }: Props) {
  const {
    formState: { errors },
    setValue,
  } = useFormContext<BiopassConfig>();
  const antiSpoofing = useWatch<BiopassConfig, "methods.face.anti_spoofing">({
    name: "methods.face.anti_spoofing",
  });
  const face = useWatch<BiopassConfig, "methods.face">({
    name: "methods.face",
  });
  const notice = antiSpoofingNotice(face);
  const aiModelValue = selectValueFor(
    antiSpoofing.enable ? antiSpoofing.model.model_id : null,
    antiSpoofModels.map((model) => model.id),
    UNAVAILABLE_AI_MODEL_OPTION,
  );

  return (
    <>
      <h4 className="font-medium my-3 text-sm">Anti-Spoofing</h4>
      <div className="flex gap-6 items-end">
        <div className="grid flex-1 min-w-0 gap-2">
          <Label
            htmlFor="anti-spoofing-method"
            className="text-xs text-muted-foreground"
          >
            AI Model
          </Label>
          <Select
            value={aiModelValue}
            onValueChange={(value) => {
              if (value === DISABLED_OPTION) {
                setValue(
                  "methods.face.anti_spoofing.enable",
                  false,
                  FIELD_UPDATE,
                );
                return;
              }

              setValue("methods.face.anti_spoofing.enable", true, FIELD_UPDATE);
              setValue(
                "methods.face.anti_spoofing.model.model_id",
                value,
                FIELD_UPDATE,
              );
            }}
          >
            <SelectTrigger id="anti-spoofing-method" className="h-10 w-full">
              <SelectValue placeholder="Select AI anti-spoofing method" />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value={DISABLED_OPTION}>Disable</SelectItem>
              {aiModelValue === UNAVAILABLE_AI_MODEL_OPTION && (
                <SelectItem value={UNAVAILABLE_AI_MODEL_OPTION} disabled>
                  Selected anti-spoofing model unavailable
                </SelectItem>
              )}
              {antiSpoofModels.length > 0 ? (
                antiSpoofModels.map((model) => (
                  <SelectItem key={model.id} value={model.id}>
                    <ModelOptionLabel model={model} />
                  </SelectItem>
                ))
              ) : (
                <SelectItem value="__no_ai_models__" disabled>
                  No anti-spoofing models available
                </SelectItem>
              )}
            </SelectContent>
          </Select>
          {errors.methods?.face?.anti_spoofing?.model?.model_id && (
            <p className="text-xs text-destructive">
              {errors.methods.face.anti_spoofing.model.model_id.message}
            </p>
          )}
        </div>
      </div>
      {notice === "photo-risk" && (
        <p
          role="alert"
          className="mt-3 flex items-start gap-2 rounded-md border border-amber-500/40 bg-amber-500/10 p-2 text-xs"
        >
          <AlertTriangle className="mt-0.5 h-3.5 w-3.5 shrink-0" />
          Anti-spoofing is off: a photo of you may unlock this account.
        </p>
      )}
      {notice === "ir-only" && (
        <p className="mt-3 flex items-start gap-2 text-xs text-muted-foreground">
          <Info className="mt-0.5 h-3.5 w-3.5 shrink-0" />
          The IR camera checks that a face is in the same place, not that it's
          alive.
        </p>
      )}
    </>
  );
}
