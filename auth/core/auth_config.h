#pragma once

#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "auth_manager.h"

namespace biopass {

// Keep in sync with CURRENT_SCHEMA_VERSION in app/src-tauri/src/config.rs.
// On mismatch readConfig() gives no config; biopass-store migrates.
inline constexpr int kCurrentSchemaVersion = 2;

// Mirrors app/src-tauri/src/config.rs.

// A `strategy.order` entry.
enum class MethodKind { Face, Fingerprint };

struct StrategyConfig {
  bool debug = false;
  // Anything other than "sequential" is parallel.
  ExecutionMode execution_mode = ExecutionMode::Parallel;
  std::vector<MethodKind> order = {MethodKind::Face, MethodKind::Fingerprint};
  std::vector<std::string> ignore_services = {"polkit-1", "pkexec"};
};

// `model_id` resolves to a model in the store via UserModels.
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
  // e.g. "/dev/video2"; nullopt = disabled.
  std::optional<std::string> ir_camera = std::nullopt;
  // Delay after warmup frames so IR LEDs and auto-exposure settle.
  // The IR check is face presence, not liveness. A printed photo the detector
  // finds in IR still passes.
  int ir_warmup_delay_ms = 300;
  // Retry budget for the IR presence check. The emitter blinks, so single
  // frames may be all white or all dark. 0 = single attempt.
  int ir_presence_timeout_ms = 1500;
};

// One colour + IR camera pair in `camera_profiles` (see camera_profile.h).
struct CameraProfile {
  // nullopt or "" = auto-select.
  std::optional<std::string> camera = std::nullopt;
  // nullopt or "" = the fallback IR camera (see camera_profile.h).
  std::optional<std::string> ir_camera = std::nullopt;
  // With no ir_camera, run without IR instead of the fallback. Anyone who
  // plugs in a device matching `camera` then skips the IR check.
  bool allow_without_ir = false;

  bool operator==(const CameraProfile&) const = default;
};

struct FaceMethodConfig {
  bool enable = true;
  uint32_t retries = 5;
  uint32_t retry_delay = 200;
  // e.g. "/dev/video0" or a /dev/v4l/by-* link; nullopt = auto-select.
  std::optional<std::string> camera = std::nullopt;
  // Tried in order; empty = `camera` + `anti_spoofing.ir_camera`.
  std::vector<CameraProfile> camera_profiles;
  DetectionConfig detection;
  RecognitionConfig recognition;
  AntiSpoofingConfig anti_spoofing;
};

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

// /var/lib/biopass/users/<uid>/config.yaml (core/user_store.h)
struct BiopassConfig {
  int schema_version = 0;
  StrategyConfig strategy = {};
  MethodsConfig methods = {};
};
// Upper bounds for the timing values in the user's config. They bound each
// wait, not a whole run. kAuthBudget (auth_deadline.h) bounds the run.
inline constexpr uint32_t kMaxFaceRetries = 10;
inline constexpr uint32_t kMaxRetryDelayMs = 5000;
inline constexpr int kMaxIrWarmupDelayMs = 5000;
inline constexpr int kMaxIrPresenceTimeoutMs = 10000;
inline constexpr uint32_t kMaxFingerprintRetries = 5;
inline constexpr uint32_t kMaxFingerprintTimeoutMs = 10000;

// Thresholds are probabilities or cosine similarities in [0, 1].
inline constexpr float kMinThreshold = 0.0f;
inline constexpr float kMaxThreshold = 1.0f;

// Puts a config into the ranges the helper relies on. readConfig() calls it
// on every config it returns.
// - A face threshold outside [kMinThreshold, kMaxThreshold] (or NaN) turns
//   face off. There is no safe value to clamp it to. The anti-spoofing
//   threshold only counts while anti-spoofing is on.
// - order keeps each method once and appends the missing ones.
//   ignore_services drops empty and repeated names.
// - Retries, delays and timeouts are clamped into [0, max].
void validateConfig(BiopassConfig& config);

// Parses config.yaml's text and runs validateConfig() on the result.
// nullopt for any bad value or another schema_version. Never a mix of parsed
// values and defaults, and never defaults alone (they would turn face back on
// for a user who turned it off).
std::optional<BiopassConfig> parseConfig(const std::string& text);
// The config.yaml of the user's store. nullopt when it is missing, fails the
// store's ownership checks or is rejected by parseConfig().
class UserStore;
std::optional<BiopassConfig> readConfig(const UserStore& store);

// Whether a faces/ entry name is a face image: .jpg, .jpeg or .png (ASCII
// case-insensitive) after a non-empty stem. Must match has_image_extension in
// the app's face.rs (both tested against auth/test/face_image_name/cases.txt).
bool hasImageExtension(const std::string& name);

}  // namespace biopass
