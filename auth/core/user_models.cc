#include "user_models.h"

#include <yaml-cpp/yaml.h>

#include "builtin_models.h"
#include "sha256.h"

namespace biopass {

namespace {

bool isName(const std::string& name) {
  if (name.empty() || name.size() > 128) {
    return false;
  }
  for (const unsigned char c : name) {
    if (c < 0x20 || c == 0x7f) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool isModelId(std::string_view id) {
  if (id.empty() || id.size() > 64) {
    return false;
  }
  for (const char c : id) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
      return false;
    }
  }
  return true;
}

std::optional<UserModels> UserModels::parse(const std::string& text) {
  UserModels out;
  if (text.empty()) {
    return out;
  }
  if (text.size() > kMaxModelsYamlBytes) {
    return std::nullopt;
  }
  try {
    const YAML::Node doc = YAML::Load(text);
    if (!doc.IsMap()) {
      return std::nullopt;
    }
    for (const auto& kv : doc) {
      const std::string key = kv.first.as<std::string>();
      if (key != "schema_version" && key != "models") {
        return std::nullopt;
      }
    }
    if (!doc["schema_version"] || doc["schema_version"].as<int>() != kModelsSchemaVersion) {
      return std::nullopt;
    }
    const YAML::Node models = doc["models"];
    if (!models || models.IsNull()) {
      return out;
    }
    if (!models.IsMap() || models.size() > kMaxCustomModels) {
      return std::nullopt;
    }
    for (const auto& kv : models) {
      const std::string id = kv.first.as<std::string>();
      const YAML::Node entry = kv.second;
      if (!isModelId(id) || findBuiltinModel(id) != nullptr || !entry.IsMap() ||
          out.custom_.count(id) != 0) {
        return std::nullopt;
      }
      ModelInfo info;
      bool has_name = false;
      for (const auto& field : entry) {
        const std::string name = field.first.as<std::string>();
        if (name == "name") {
          has_name = isName(field.second.as<std::string>());
        } else if (name == "task") {
          info.task = field.second.as<std::string>();
        } else if (name == "architecture") {
          if (!field.second.IsNull()) {
            info.architecture = field.second.as<std::string>();
          }
        } else if (name == "sha256") {
          info.sha256 = field.second.as<std::string>();
        } else {
          return std::nullopt;
        }
      }
      const bool anti_spoofing = info.task == "anti_spoofing";
      if (!has_name || !isSha256Hex(info.sha256) ||
          !(anti_spoofing || info.task == "detection" || info.task == "recognition")) {
        return std::nullopt;
      }
      if (anti_spoofing ? !(info.architecture == "mobilenetv3" || info.architecture == "minifasv2")
                        : !info.architecture.empty()) {
        return std::nullopt;
      }
      out.custom_.emplace(id, std::move(info));
    }
  } catch (const YAML::Exception&) {
    return std::nullopt;
  }
  return out;
}

std::optional<ModelInfo> UserModels::resolve(std::string_view model_id) const {
  if (const BuiltinModel* builtin = findBuiltinModel(model_id)) {
    return ModelInfo{std::string(builtin->sha256), std::string(builtin->task),
                     std::string(builtin->architecture)};
  }
  const auto it = custom_.find(model_id);
  if (it == custom_.end()) {
    return std::nullopt;
  }
  return it->second;
}

}  // namespace biopass
