#pragma once

#include <string_view>

namespace biopass {

enum class OnnxScan {
  Clean,         // an ONNX ModelProto with every tensor stored inline
  ExternalData,  // some tensor keeps its data in another file
  Malformed,     // not a parseable ModelProto, or nested too deep to check
};

// Walks the protobuf of an ONNX model without running ONNX Runtime and looks
// for tensors with external data (TensorProto.external_data, or
// data_location = EXTERNAL) in the graph, its subgraphs, functions and
// training graphs. ONNX Runtime opens such a file by path while it builds a
// session, so root code must only ever load models this returns Clean for.
OnnxScan scanOnnx(std::string_view bytes);

}  // namespace biopass
