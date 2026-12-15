import type { BiopassConfig } from "@/types/config";

// For tests: the app's default config (auth/test/config/defaults.yaml).
export function makeConfig(
  face: { enable?: boolean; antiSpoofing?: boolean } = {},
  ids: { detection?: string; recognition?: string; antiSpoofing?: string } = {},
): BiopassConfig {
  return {
    schema_version: 2,
    strategy: {
      debug: false,
      execution_mode: "parallel",
      order: ["face", "fingerprint"],
      ignore_services: ["polkit-1", "pkexec"],
    },
    methods: {
      face: {
        enable: face.enable ?? true,
        retries: 5,
        retry_delay: 200,
        camera: null,
        camera_profiles: [],
        detection: {
          model_id: ids.detection ?? "yolov8n-face",
          threshold: 0.5,
        },
        recognition: {
          model_id: ids.recognition ?? "edgeface-s-gamma-05",
          threshold: 0.5,
        },
        anti_spoofing: {
          enable: face.antiSpoofing ?? false,
          model: {
            model_id: ids.antiSpoofing ?? "mobilenetv3-antispoof",
            threshold: 0.8,
          },
          ir_camera: null,
          ir_warmup_delay_ms: 300,
          ir_presence_timeout_ms: 1500,
        },
      },
      fingerprint: { enable: false, retries: 1, timeout: 5000 },
    },
  };
}
