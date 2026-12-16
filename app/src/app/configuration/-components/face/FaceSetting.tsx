import { useMemo } from "react";
import { AdvancedSection } from "./AdvancedSection";
import { CameraProfilesSection } from "./CameraProfilesSection";
import { FaceCapture } from "./FaceCapture";
import { FaceModelsSection } from "./FaceModelsSection";
import { SecurityPreset } from "./SecurityPreset";
import { TestLoginButton } from "./TestLoginButton";
import { useModels } from "./useModels";
import { useVideoDevices } from "./useVideoDevices";

export function FaceSetting() {
  const models = useModels();
  const videoDevices = useVideoDevices();

  const modelsByTask = useMemo(
    () => ({
      detection: models.filter((m) => m.task === "detection"),
      recognition: models.filter((m) => m.task === "recognition"),
      anti_spoofing: models.filter((m) => m.task === "anti_spoofing"),
    }),
    [models],
  );

  return (
    <div className="grid gap-4">
      <SecurityPreset />

      <TestLoginButton />

      <CameraProfilesSection videoDevices={videoDevices} />

      <FaceCapture videoDevices={videoDevices} />

      <FaceModelsSection
        detectionModels={modelsByTask.detection}
        recognitionModels={modelsByTask.recognition}
        antiSpoofModels={modelsByTask.anti_spoofing}
      />

      <AdvancedSection />
    </div>
  );
}
