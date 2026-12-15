#pragma once

#include <onnxruntime_cxx_api.h>

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fs_user.h"
#include "model_store.h"

namespace biopass {

// A model's bytes, read from the store (makeEngineFromStore) or, in the test
// tools, from a path (loadModelFile). Never a device or FIFO.
struct ModelBytes {
  std::string data;
};

// For the test tools: a path the caller may open directly. Regular files only.
ModelBytes loadModelFile(const std::string& path);

class OnnxSession {
 public:
  OnnxSession(const ModelBytes& model, const char* log_name);

  std::vector<Ort::Value> run(std::vector<float>& input, const std::vector<int64_t>& shape);

  std::vector<int64_t> inputShape() const;

 private:
  Ort::Env env_;
  std::unique_ptr<Ort::Session> session_;
  Ort::AllocatorWithDefaultOptions allocator_;
  std::vector<std::string> input_names_str_;
  std::vector<std::string> output_names_str_;
  std::vector<const char*> input_names_cstr_;
  std::vector<const char*> output_names_cstr_;
};

// Logs keep only the first line of ONNX Runtime's multi-line load errors.
inline std::string firstLine(const std::string& text) { return text.substr(0, text.find('\n')); }

// Builds an engine from the model named by `sha256` in the root-owned store.
// readStoreModel() refuses a model with external tensor data, so ONNX Runtime opens
// no file itself. Reading and building run as the user (fs_user.h): the store is
// world-readable, and any file ONNX Runtime did open would get the user's
// permissions, not root's. Pool threads keep the user's filesystem ids.
template <typename Engine, typename... Args>
std::unique_ptr<Engine> makeEngineFromStore(const std::string& username, const StoreRoot& root,
                                            const std::string& sha256, Args&&... args) {
  ScopedFsUser as_user(username);
  if (!as_user.ok()) {
    throw std::runtime_error("cannot switch to user " + username + " to load a model");
  }
  ModelBytes model;
  if (readStoreModel(root, sha256, model.data) != StoreRead::Ok) {
    throw std::runtime_error("model " + sha256 + " is not installed or not usable");
  }
  return std::make_unique<Engine>(model, std::forward<Args>(args)...);
}

}  // namespace biopass
