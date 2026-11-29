#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace biopass {

struct ModelInfo {
  // 64 lowercase hex characters: the model's file in the store
  // (core/model_store.h).
  std::string sha256;
  std::string task;  // detection | recognition | anti_spoofing
  // e.g. "minifasv2"; empty for tasks with a single implementation.
  std::string architecture;
};

// A user's model ids: the built-in models (core/builtin_models.h) plus the
// custom ones in the store's models.yaml:
//
//   schema_version: 1
//   models:
//     <id>: {name: ..., task: ..., architecture: ..., sha256: ...}
//
// Strict: an id is 1-64 characters of [a-z0-9-] and never a built-in id;
// task is one of the three above; architecture is mobilenetv3 or minifasv2
// for anti_spoofing and absent otherwise; sha256 is 64 lowercase hex
// characters; name is 1-128 bytes without control characters; no other keys.
class UserModels {
 public:
  // Built-in models only.
  UserModels() = default;

  // nullopt when anything in `text` breaks the rules above. Empty text is
  // "no custom models".
  static std::optional<UserModels> parse(const std::string& text);

  // nullopt for an unknown id; never throws.
  std::optional<ModelInfo> resolve(std::string_view model_id) const;

  size_t customCount() const { return custom_.size(); }

 private:
  std::map<std::string, ModelInfo, std::less<>> custom_;
};

inline constexpr int kModelsSchemaVersion = 1;
inline constexpr size_t kMaxModelsYamlBytes = 256 << 10;
inline constexpr size_t kMaxCustomModels = 64;

// 1-64 characters of [a-z0-9-].
bool isModelId(std::string_view id);

}  // namespace biopass
