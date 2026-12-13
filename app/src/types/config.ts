// Generated from the Rust side (@/bindings). `_Serialize` shapes have every field present.
import type {
  BiopassConfig_Serialize,
  DownloadProgress_Serialize,
  Model_Serialize,
  StoreView_Serialize,
} from "@/bindings";

export type {
  ExecutionMode,
  FaceEntry,
  ModelTask,
  VideoDeviceInfo,
} from "@/bindings";

export type BiopassConfig = BiopassConfig_Serialize;
export type Model = Model_Serialize;
export type StoreView = StoreView_Serialize;
export type ModelDownloadProgress = DownloadProgress_Serialize;

// `order` stays string[] because the app keeps whatever config.yaml holds and the helper drops unknown names.
export type MethodKind = "face" | "fingerprint";

// Anti-spoofing only. The app stores it as a string (Model.architecture).
export type AntiSpoofArchitecture = "mobilenetv3" | "minifasv2";
