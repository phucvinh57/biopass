#pragma once

#include <sys/types.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "auth_manager.h"

namespace biopass {

// Keep in sync with CURRENT_SCHEMA_VERSION in app/src-tauri/src/config.rs.
inline constexpr int kCurrentSchemaVersion = 2;

enum class MethodKind { Face, Fingerprint };

struct StrategyConfig {
  bool debug = false;
  ExecutionMode execution_mode = ExecutionMode::Parallel;
  std::vector<MethodKind> order = {MethodKind::Face, MethodKind::Fingerprint};
  std::vector<std::string> ignore_services = {"polkit-1", "pkexec"};
};

struct DetectionConfig {
  std::string model_id;
  float threshold = 0.5f;
};

struct RecognitionConfig {
  std::string model_id;
  float threshold = 0.5f;
};

struct AntiSpoofingModelConfig {
  std::string model_id;
  float threshold = 0.8f;
};

struct AntiSpoofingConfig {
  bool enable = false;
  AntiSpoofingModelConfig model;
  std::optional<std::string> ir_camera = std::nullopt;
  // The IR check is face presence and position, not liveness: an IR face must sit at
  // roughly the same place and size as the matched RGB face. A printed photo held in
  // that spot, that the detector finds in IR, still passes.
  int ir_warmup_delay_ms = 300;
  // The emitter blinks, so single frames can be all white or all dark.
  int ir_presence_timeout_ms = 1500;
};

inline constexpr float kMinIrAreaRatio = 0.0625f;
inline constexpr float kMaxIrAreaRatio = 16.0f;
inline constexpr float kMinIrAreaRatioTolerance = 1.0f;
inline constexpr float kMaxIrAreaRatioTolerance = 3.0f;
inline constexpr float kDefaultIrAreaRatioTolerance = 2.0f;

struct IrCalibration {
  std::array<uint32_t, 2> rgb_size{};
  std::array<uint32_t, 2> ir_size{};
  float area_ratio = 1.0f;

  bool operator==(const IrCalibration&) const = default;
};

bool validIrCalibration(const IrCalibration& calibration);

struct CameraProfile {
  std::optional<std::string> camera = std::nullopt;
  std::optional<std::string> ir_camera = std::nullopt;
  // Anyone who plugs in a device matching `camera` then skips the IR check.
  bool allow_without_ir = false;
  std::optional<IrCalibration> ir_calibration;
  std::optional<float> ir_area_ratio_tolerance;

  bool operator==(const CameraProfile&) const = default;
};

struct FaceMethodConfig {
  bool enable = true;
  uint32_t retries = 5;
  uint32_t retry_delay = 200;
  std::optional<std::string> camera = std::nullopt;
  std::vector<CameraProfile> camera_profiles;
  DetectionConfig detection;
  RecognitionConfig recognition;
  AntiSpoofingConfig anti_spoofing;
};

// The three model ids a face config names. An unset one is empty.
inline std::array<const std::string*, 3> faceModelIds(const FaceMethodConfig& face) {
  return {&face.detection.model_id, &face.recognition.model_id, &face.anti_spoofing.model.model_id};
}

// No enrolled-fingers field: fprintd is the source of truth.
struct FingerprintMethodConfig {
  bool enable = false;
  uint32_t retries = 1;
  uint32_t timeout = 5000;
};

struct MethodsConfig {
  FaceMethodConfig face;
  FingerprintMethodConfig fingerprint;
};

struct BiopassConfig {
  int schema_version = 0;
  StrategyConfig strategy = {};
  MethodsConfig methods = {};
};
inline constexpr uint32_t kMaxFaceRetries = 10;
inline constexpr uint32_t kMaxRetryDelayMs = 5000;
inline constexpr int kMaxIrWarmupDelayMs = 5000;
inline constexpr int kMaxIrPresenceTimeoutMs = 10000;
inline constexpr uint32_t kMaxFingerprintRetries = 5;
inline constexpr uint32_t kMaxFingerprintTimeoutMs = 10000;

inline constexpr float kMinThreshold = 0.0f;
inline constexpr float kMaxThreshold = 1.0f;

// A face threshold outside [kMinThreshold, kMaxThreshold] (or NaN) turns face
// off, since there is no safe value to clamp it to.
void validateConfig(BiopassConfig& config);

// nullopt for any bad value or another schema_version. Never defaults alone,
// which would turn face back on for a user who turned it off.
std::optional<BiopassConfig> parseConfig(const std::string& text);
class UserStore;
std::optional<BiopassConfig> readConfig(const UserStore& store);

// Must match has_image_extension in the app's store.rs (see
// auth/test/face_image_name/cases.txt).
bool hasImageExtension(const std::string& name);

}  // namespace biopass
