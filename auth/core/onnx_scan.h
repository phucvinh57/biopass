#pragma once

#include <string_view>

namespace biopass {

enum class OnnxScan {
  Clean,
  ExternalData,
  Malformed,
};

// ONNX Runtime opens external tensor data by path while building a session,
// so root code must only load models this returns Clean for.
OnnxScan scanOnnx(std::string_view bytes);

}  // namespace biopass
