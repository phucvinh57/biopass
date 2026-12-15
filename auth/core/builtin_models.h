#pragma once

#include <string_view>

namespace biopass {

// `sha256` also names the file in the models bucket. Must match KNOWN_MODELS in
// app/src-tauri/src/models.rs (checked by test/builtin_models).
struct BuiltinModel {
  std::string_view id;
  std::string_view task;
  std::string_view architecture;
  std::string_view sha256;
};

inline constexpr BuiltinModel kBuiltinModels[] = {
    {"yolov8n-face", "detection", "",
     "3e81709ceaae911db2dd23bed39aa1fc980b6320e8a8bbf8b587b2a8feaa5a5a"},
    {"edgeface-s-gamma-05", "recognition", "",
     "cdc2ced431b4bf071c92f2fe8bb6ed4b5017be4175b4375eaa6e14b255f831ce"},
    {"edgeface-xs-gamma-06", "recognition", "",
     "619ffe6f9df592e250e900ed135c2de3d620f6bc0a913f7d0432fa0735073a53"},
    {"mobilenetv3-antispoof", "anti_spoofing", "mobilenetv3",
     "a90d32b1f217658d1eb1ea05d9248d07fbd05c8ee41b4baa4c36b5cde30d40f4"},
    {"minifas-v2", "anti_spoofing", "minifasv2",
     "af2381b88f38769222ed93379e12444e2a50814575de1c46170de570c55a42b6"},
};

constexpr const BuiltinModel* findBuiltinModel(std::string_view id) {
  for (const BuiltinModel& m : kBuiltinModels) {
    if (m.id == id) {
      return &m;
    }
  }
  return nullptr;
}

constexpr const BuiltinModel* findBuiltinModelBySha256(std::string_view sha256) {
  for (const BuiltinModel& m : kBuiltinModels) {
    if (m.sha256 == sha256) {
      return &m;
    }
  }
  return nullptr;
}

}  // namespace biopass
