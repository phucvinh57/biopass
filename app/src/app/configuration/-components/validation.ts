import { toast } from "sonner";
import { z } from "zod";
import { CONFIG_LIMITS } from "@/bindings";
import { cmd } from "@/commands";
import type { BiopassConfig } from "@/types/config";
import { configProblem } from "./configProblem";
import { hasIrChoice } from "./face/selectValue";

// Ranges mirror CONFIG_LIMITS in app/src-tauri/src/config.rs. The helper clamps values above the maxima
// and turns face off for a threshold outside its range.
const limits = CONFIG_LIMITS;

const thresholdSchema = z
  .number("Threshold must be a number")
  .min(
    limits.threshold.min,
    `Threshold must be at least ${limits.threshold.min * 100}%`,
  )
  .max(
    limits.threshold.max,
    `Threshold must be at most ${limits.threshold.max * 100}%`,
  );

function intSchema(
  label: string,
  range: { readonly min: number; readonly max: number },
  unit = "",
) {
  return z
    .number(`${label} must be a number`)
    .int(`${label} must be a whole number`)
    .min(range.min, `${label} must be at least ${range.min}${unit}`)
    .max(range.max, `${label} must be at most ${range.max}${unit}`);
}

export const biopassConfigSchema = z.object({
  schema_version: z.number(),
  strategy: z.object({
    debug: z.boolean(),
    execution_mode: z.enum(["sequential", "parallel"]),
    order: z.array(z.string()),
    ignore_services: z.array(z.string()),
  }),
  methods: z.object({
    face: z
      .object({
        enable: z.boolean(),
        camera: z.string().nullable(),
        camera_profiles: z.array(
          z.object({
            camera: z.string().nullable(),
            ir_camera: z.string().nullable(),
            allow_without_ir: z.boolean(),
            ir_calibration: z
              .object({
                rgb_size: z.tuple([
                  z.number().int().min(1).max(16384),
                  z.number().int().min(1).max(16384),
                ]),
                ir_size: z.tuple([
                  z.number().int().min(1).max(16384),
                  z.number().int().min(1).max(16384),
                ]),
                area_ratio: z
                  .number()
                  .min(limits.ir_area_ratio.min)
                  .max(limits.ir_area_ratio.max),
              })
              .optional(),
            ir_area_ratio_tolerance: z
              .number()
              .min(limits.ir_area_ratio_tolerance.min)
              .max(limits.ir_area_ratio_tolerance.max)
              .optional(),
          }),
        ),
        retries: intSchema("Max retries", limits.face_retries),
        retry_delay: intSchema("Retry delay", limits.retry_delay_ms, " ms"),
        detection: z.object({
          model_id: z.string(),
          threshold: thresholdSchema,
        }),
        recognition: z.object({
          model_id: z.string(),
          threshold: thresholdSchema,
        }),
        anti_spoofing: z.object({
          enable: z.boolean(),
          model: z.object({
            model_id: z.string(),
            threshold: thresholdSchema,
          }),
          ir_camera: z.string().nullable(),
          ir_warmup_delay_ms: intSchema(
            "IR warmup delay",
            limits.ir_warmup_delay_ms,
            " ms",
          ),
          ir_presence_timeout_ms: intSchema(
            "IR presence timeout",
            limits.ir_presence_timeout_ms,
            " ms",
          ),
        }),
      })
      // The camera UI edits profiles only (see migrateCameraProfiles).
      .superRefine((face, ctx) => {
        if (!face.enable) return;
        if (face.camera_profiles.length === 0) {
          ctx.addIssue({
            code: "custom",
            message: "Add at least one camera profile",
            path: ["camera_profiles"],
          });
        }
        face.camera_profiles.forEach((profile, index) => {
          if (!profile.camera) {
            ctx.addIssue({
              code: "custom",
              message: "Choose a camera",
              path: ["camera_profiles", index, "camera"],
            });
          }
          if (hasIrChoice(profile)) return;
          ctx.addIssue({
            code: "custom",
            message: "Choose an IR camera, or None",
            path: ["camera_profiles", index, "ir_camera"],
          });
        });
      }),
    fingerprint: z.object({
      enable: z.boolean(),
      retries: intSchema("Max retries", limits.fingerprint_retries),
      timeout: intSchema("Timeout", limits.fingerprint_timeout_ms, " ms"),
    }),
  }),
});

// Model checks need the live model list, so they run async outside the zod schema.
export async function validateConfig(config: BiopassConfig): Promise<boolean> {
  const models = await cmd.models.list();
  let faceCount: number | null = null;
  if (config.methods.face.enable) {
    try {
      faceCount = (await cmd.face.listImages()).length;
    } catch (err) {
      console.error("Failed to check face samples:", err);
    }
  }
  const problem = configProblem(config, models, faceCount);
  if (problem) toast.error(problem);
  return problem === null;
}
