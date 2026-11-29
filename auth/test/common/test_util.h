#pragma once

// Shared by the store tests: a PASS/FAIL counter, temp dirs and a minimal
// protobuf writer for building ONNX models.

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace testutil {

inline int g_failures = 0;

inline void expect(bool cond, const std::string& what) {
  std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", what.c_str());
  if (!cond) {
    g_failures++;
  }
}

inline int finish() {
  std::printf("%s\n", g_failures == 0 ? "ALL PASS" : "FAILURES");
  return g_failures == 0 ? 0 : 1;
}

// A fresh directory under /tmp, 0755, owned by the test user.
inline std::string makeTempDir() {
  std::string tmpl = "/tmp/biopass-test-XXXXXX";
  if (mkdtemp(tmpl.data()) == nullptr) {
    std::printf("mkdtemp failed\n");
    exit(1);
  }
  chmod(tmpl.c_str(), 0755);
  return tmpl;
}

inline void writeFile(const std::string& path, const std::string& content) {
  std::ofstream(path, std::ios::binary) << content;
}

inline std::string readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

inline mode_t modeOf(const std::string& path) {
  struct stat st{};
  return lstat(path.c_str(), &st) == 0 ? (st.st_mode & 07777) : 0;
}

inline bool exists(const std::string& path) {
  struct stat st{};
  return lstat(path.c_str(), &st) == 0;
}

// Minimal protobuf writer, enough for the ONNX messages below.
inline std::string varint(uint64_t v) {
  std::string out;
  while (v >= 0x80) {
    out.push_back(static_cast<char>((v & 0x7f) | 0x80));
    v >>= 7;
  }
  out.push_back(static_cast<char>(v));
  return out;
}

inline std::string intField(int field, uint64_t v) { return varint(field << 3 | 0) + varint(v); }

inline std::string bytesField(int field, const std::string& v) {
  return varint(field << 3 | 2) + varint(v.size()) + v;
}

// TensorProto W: float[16]. Inline zeros, or 64 bytes kept in `location`.
inline std::string tensorW(const std::string& external_location = "") {
  std::string tensor = intField(1, 16)        // dims: [16]
                       + intField(2, 1)       // data_type: FLOAT
                       + bytesField(8, "W");  // name
  if (external_location.empty()) {
    tensor += bytesField(9, std::string(64, '\0'));  // raw_data
  } else {
    tensor += bytesField(13, bytesField(1, "location") + bytesField(2, external_location)) +
              bytesField(13, bytesField(1, "length") + bytesField(2, "64")) +
              intField(14, 1);  // data_location: EXTERNAL
  }
  return tensor;
}

// ModelProto around a graph: ir_version, graph, opset_import.
inline std::string modelWithGraph(const std::string& graph) {
  return intField(1, 8) + bytesField(7, graph) + bytesField(8, bytesField(1, "") + intField(2, 13));
}

// GraphProto computing Y = X + W, with `initializer` as W and `extra`
// appended (more nodes, sparse initializers, ...).
inline std::string addGraph(const std::string& initializer, const std::string& extra = "") {
  const std::string node =
      bytesField(1, "X") + bytesField(1, "W") + bytesField(2, "Y") + bytesField(4, "Add");
  const std::string type =
      bytesField(1, intField(1, 1) + bytesField(2, bytesField(1, intField(1, 16))));
  const std::string input = bytesField(1, "X") + bytesField(2, type);
  const std::string output = bytesField(1, "Y") + bytesField(2, type);
  return bytesField(1, node) + bytesField(2, "g") + bytesField(5, initializer) +
         bytesField(11, input) + bytesField(12, output) + extra;
}

// Model: Y = X + W with W stored inline. Adding an input and using more than
// one element keep the graph optimizers from touching W.
inline std::string cleanModel() { return modelWithGraph(addGraph(tensorW())); }

// The same model with W's 64 bytes in the file `location`. For a model
// loaded from bytes, ORT resolves `location` against the working directory.
inline std::string externalDataModel(const std::string& location) {
  return modelWithGraph(addGraph(tensorW(location)));
}

}  // namespace testutil
