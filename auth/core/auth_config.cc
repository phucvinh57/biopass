#include "auth_config.h"

#include <spdlog/spdlog.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <utility>

#include "user_store.h"

namespace biopass {

namespace {

constexpr MethodKind kAllMethods[] = {MethodKind::Face, MethodKind::Fingerprint};

// NaN fails both comparisons, so it is out of range too.
bool thresholdInRange(float t) { return t >= kMinThreshold && t <= kMaxThreshold; }

std::vector<MethodKind> normalizeOrder(const std::vector<MethodKind>& order) {
  std::vector<MethodKind> out;
  for (const MethodKind method : order) {
    if (std::find(out.begin(), out.end(), method) == out.end()) {
      out.push_back(method);
    }
  }
  for (const MethodKind method : kAllMethods) {
    if (std::find(out.begin(), out.end(), method) == out.end()) {
      out.push_back(method);
    }
  }
  return out;
}

std::vector<std::string> dedupeServices(const std::vector<std::string>& services) {
  std::vector<std::string> out;
  for (const auto& service : services) {
    if (!service.empty() && std::find(out.begin(), out.end(), service) == out.end()) {
      out.push_back(service);
    }
  }
  return out;
}

// A threshold outside [0, 1] can only loosen a check. Recognition matches on
// similarity > threshold (-2 lets any face in). Anti-spoofing flags a spoof on
// probability >= threshold (above 1 or NaN never does).
bool faceThresholdsValid(const FaceMethodConfig& face) {
  return thresholdInRange(face.detection.threshold) &&
         thresholdInRange(face.recognition.threshold) &&
         (!face.anti_spoofing.enable || thresholdInRange(face.anti_spoofing.model.threshold));
}

}  // namespace

bool validIrCalibration(const IrCalibration& calibration) {
  const auto valid_size = [](const auto& size) {
    return size[0] > 0 && size[0] <= 16384 && size[1] > 0 && size[1] <= 16384;
  };
  return valid_size(calibration.rgb_size) && valid_size(calibration.ir_size) &&
         calibration.area_ratio >= kMinIrAreaRatio && calibration.area_ratio <= kMaxIrAreaRatio;
}

void validateConfig(BiopassConfig& config) {
  StrategyConfig& strategy = config.strategy;
  strategy.order = normalizeOrder(strategy.order);
  strategy.ignore_services = dedupeServices(strategy.ignore_services);

  FaceMethodConfig& face = config.methods.face;
  if (face.enable && !faceThresholdsValid(face)) {
    spdlog::warn("Biopass: a face threshold is outside [{}, {}], face is disabled", kMinThreshold,
                 kMaxThreshold);
    face.enable = false;
  }
  face.retries = std::min(face.retries, kMaxFaceRetries);
  face.retry_delay = std::min(face.retry_delay, kMaxRetryDelayMs);
  face.anti_spoofing.ir_warmup_delay_ms =
      std::clamp(face.anti_spoofing.ir_warmup_delay_ms, 0, kMaxIrWarmupDelayMs);
  face.anti_spoofing.ir_presence_timeout_ms =
      std::clamp(face.anti_spoofing.ir_presence_timeout_ms, 0, kMaxIrPresenceTimeoutMs);

  FingerprintMethodConfig& fp = config.methods.fingerprint;
  fp.retries = std::min(fp.retries, kMaxFingerprintRetries);
  if (fp.timeout == 0 || fp.timeout > kMaxFingerprintTimeoutMs) {
    fp.timeout = kMaxFingerprintTimeoutMs;
  }
}

namespace {

template <typename T>
void readIf(const YAML::Node& node, const char* key, T& out) {
  if (node[key]) {
    out = node[key].as<T>();
  }
}

// A YAML 1.2 core bool, as the app's parser reads it. yaml-cpp's as<bool>()
// also takes yes/on/y. For a security setting those must reject the config.
void readStrictBool(const YAML::Node& node, const char* key, bool& out) {
  const YAML::Node value = node[key];
  if (!value) {
    return;
  }
  if (value.IsScalar() && value.Tag() == "?") {
    const std::string& text = value.Scalar();
    if (text == "true" || text == "True" || text == "TRUE") {
      out = true;
      return;
    }
    if (text == "false" || text == "False" || text == "FALSE") {
      out = false;
      return;
    }
  }
  throw YAML::RepresentationException(value.Mark(), std::string(key) + " is not true or false");
}

void readOptionalString(const YAML::Node& node, const char* key, std::optional<std::string>& out) {
  if (node[key] && !node[key].IsNull()) {
    out = node[key].as<std::string>();
  }
}

ExecutionMode parseExecutionMode(const std::string& name) {
  return name == "sequential" ? ExecutionMode::Sequential : ExecutionMode::Parallel;
}

std::optional<MethodKind> parseMethodKind(const std::string& name) {
  if (name == "face") {
    return MethodKind::Face;
  }
  if (name == "fingerprint") {
    return MethodKind::Fingerprint;
  }
  return std::nullopt;
}

void parseStrategy(const YAML::Node& s, StrategyConfig& out) {
  readIf(s, "debug", out.debug);
  if (s["execution_mode"]) {
    out.execution_mode = parseExecutionMode(s["execution_mode"].as<std::string>());
  }
  if (s["order"] && s["order"].IsSequence()) {
    out.order.clear();
    for (const auto& m : s["order"]) {
      if (const std::optional<MethodKind> method = parseMethodKind(m.as<std::string>())) {
        out.order.push_back(*method);
      }
    }
  }
  if (s["ignore_services"]) {
    out.ignore_services.clear();
    if (s["ignore_services"].IsSequence()) {
      for (const auto& item : s["ignore_services"]) {
        if (item.IsScalar()) {
          out.ignore_services.push_back(item.as<std::string>());
        }
      }
    }
  }
}

void parseAntiSpoofing(const YAML::Node& a, AntiSpoofingConfig& out) {
  readIf(a, "enable", out.enable);
  if (a["model"] && a["model"].IsMap()) {
    readIf(a["model"], "model_id", out.model.model_id);
    readIf(a["model"], "threshold", out.model.threshold);
  }
  readOptionalString(a, "ir_camera", out.ir_camera);
  readIf(a, "ir_warmup_delay_ms", out.ir_warmup_delay_ms);
  readIf(a, "ir_presence_timeout_ms", out.ir_presence_timeout_ms);
}

void parseCameraProfiles(const YAML::Node& node, std::vector<CameraProfile>& out) {
  if (node.IsNull()) {
    out.clear();
    return;
  }
  if (!node.IsSequence()) {
    throw YAML::RepresentationException(node.Mark(), "camera_profiles is not a list");
  }
  out.clear();
  for (const auto& item : node) {
    if (!item.IsMap()) {
      throw YAML::RepresentationException(item.Mark(), "camera_profiles entry is not a map");
    }
    CameraProfile profile;
    readOptionalString(item, "camera", profile.camera);
    readOptionalString(item, "ir_camera", profile.ir_camera);
    readStrictBool(item, "allow_without_ir", profile.allow_without_ir);
    if (item["ir_calibration"] && !item["ir_calibration"].IsNull()) {
      const auto& node = item["ir_calibration"];
      IrCalibration calibration;
      calibration.rgb_size = node["rgb_size"].as<std::array<uint32_t, 2>>();
      calibration.ir_size = node["ir_size"].as<std::array<uint32_t, 2>>();
      calibration.area_ratio = node["area_ratio"].as<float>();
      if (!validIrCalibration(calibration) || !profile.camera || profile.camera->empty() ||
          !profile.ir_camera || profile.ir_camera->empty()) {
        throw YAML::RepresentationException(node.Mark(), "invalid IR calibration");
      }
      profile.ir_calibration = calibration;
    }
    if (item["ir_area_ratio_tolerance"] && !item["ir_area_ratio_tolerance"].IsNull()) {
      const float tolerance = item["ir_area_ratio_tolerance"].as<float>();
      if (!(tolerance >= kMinIrAreaRatioTolerance && tolerance <= kMaxIrAreaRatioTolerance)) {
        throw YAML::RepresentationException(item.Mark(), "invalid IR area ratio tolerance");
      }
      profile.ir_area_ratio_tolerance = tolerance;
    }
    out.push_back(std::move(profile));
  }
}

void parseFace(const YAML::Node& f, FaceMethodConfig& out) {
  readIf(f, "enable", out.enable);
  readIf(f, "retries", out.retries);
  readIf(f, "retry_delay", out.retry_delay);
  if (f["detection"]) {
    readIf(f["detection"], "model_id", out.detection.model_id);
    readIf(f["detection"], "threshold", out.detection.threshold);
  }
  if (f["recognition"]) {
    readIf(f["recognition"], "model_id", out.recognition.model_id);
    readIf(f["recognition"], "threshold", out.recognition.threshold);
  }
  readOptionalString(f, "camera", out.camera);
  if (f["camera_profiles"]) {
    parseCameraProfiles(f["camera_profiles"], out.camera_profiles);
  }
  if (f["anti_spoofing"]) {
    parseAntiSpoofing(f["anti_spoofing"], out.anti_spoofing);
  }
}

void parseFingerprint(const YAML::Node& fp, FingerprintMethodConfig& out) {
  readIf(fp, "enable", out.enable);
  readIf(fp, "retries", out.retries);
  readIf(fp, "timeout", out.timeout);
}

BiopassConfig parseDocument(const YAML::Node& yaml) {
  BiopassConfig config;
  config.schema_version = kCurrentSchemaVersion;
  if (yaml["strategy"]) {
    parseStrategy(yaml["strategy"], config.strategy);
  }
  if (yaml["methods"]) {
    const YAML::Node& m = yaml["methods"];
    if (m["face"]) {
      parseFace(m["face"], config.methods.face);
    }
    if (m["fingerprint"]) {
      parseFingerprint(m["fingerprint"], config.methods.fingerprint);
    }
  }
  return config;
}

}  // namespace

std::optional<BiopassConfig> parseConfig(const std::string& text) {
  // No config unless the whole document parses. Defaults would turn face on
  // for a user who turned it off.
  try {
    const YAML::Node yaml = YAML::Load(text);

    const int schema_version = yaml["schema_version"] ? yaml["schema_version"].as<int>() : 0;
    if (schema_version != kCurrentSchemaVersion) {
      spdlog::warn("Biopass: config.yaml schema_version {} does not match expected {}, ignoring it",
                   schema_version, kCurrentSchemaVersion);
      return std::nullopt;
    }
    BiopassConfig config = parseDocument(yaml);
    validateConfig(config);
    return config;
  } catch (const YAML::Exception& e) {
    spdlog::error("Biopass: Failed to parse config: {}, ignoring it", e.what());
    return std::nullopt;
  }
}

std::optional<BiopassConfig> readConfig(const UserStore& store) {
  const std::optional<std::string> text = store.readFile("config.yaml", kMaxStoreConfigBytes);
  if (!text) {
    return std::nullopt;
  }
  return parseConfig(*text);
}

bool hasImageExtension(const std::string& name) {
  const size_t dot = name.rfind('.');
  if (dot == std::string::npos || dot == 0)
    return false;
  std::string ext = name.substr(dot + 1);
  for (char& ch : ext) {
    if (ch >= 'A' && ch <= 'Z')
      ch = static_cast<char>(ch - 'A' + 'a');
  }
  return ext == "jpg" || ext == "jpeg" || ext == "png";
}

}  // namespace biopass
