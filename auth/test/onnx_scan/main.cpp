// Checks scanOnnx() (core/onnx_scan.h): a model with inline tensors is Clean,
// external data is found wherever a tensor can sit, and broken or too deeply
// nested input is Malformed. Also checks SHA-256 (core/sha256.h) against the
// FIPS 180-4 vectors, and the repo's models against the built-in pins.

#include <string>

#include "builtin_models.h"
#include "onnx_scan.h"
#include "sha256.h"
#include "test_util.h"

using namespace testutil;
using biopass::OnnxScan;
using biopass::scanOnnx;

namespace {

// NodeProto "If" with one attribute.
std::string nodeWithAttribute(const std::string& attribute) {
  return bytesField(4, "If") + bytesField(5, bytesField(1, "a") + attribute);
}

void scanChecks() {
  expect(scanOnnx(cleanModel()) == OnnxScan::Clean, "inline tensors are clean");
  expect(scanOnnx(externalDataModel("w.bin")) == OnnxScan::ExternalData,
         "external data in an initializer");

  const std::string external = tensorW("w.bin");
  const std::string subgraph = addGraph(external);
  expect(scanOnnx(modelWithGraph(
             addGraph(tensorW(), bytesField(1, nodeWithAttribute(bytesField(6, subgraph)))))) ==
             OnnxScan::ExternalData,
         "external data in a subgraph attribute (g)");
  expect(scanOnnx(modelWithGraph(
             addGraph(tensorW(), bytesField(1, nodeWithAttribute(bytesField(11, subgraph)))))) ==
             OnnxScan::ExternalData,
         "external data in a subgraph list attribute (graphs)");
  expect(scanOnnx(modelWithGraph(
             addGraph(tensorW(), bytesField(1, nodeWithAttribute(bytesField(5, external)))))) ==
             OnnxScan::ExternalData,
         "external data in a tensor attribute (t)");
  expect(scanOnnx(modelWithGraph(
             addGraph(tensorW(), bytesField(1, nodeWithAttribute(bytesField(10, external)))))) ==
             OnnxScan::ExternalData,
         "external data in a tensor list attribute (tensors)");
  expect(scanOnnx(modelWithGraph(addGraph(tensorW(), bytesField(15, bytesField(1, external))))) ==
             OnnxScan::ExternalData,
         "external data in a sparse initializer's values");
  expect(scanOnnx(modelWithGraph(addGraph(tensorW(), bytesField(15, bytesField(2, external))))) ==
             OnnxScan::ExternalData,
         "external data in a sparse initializer's indices");
  expect(
      scanOnnx(modelWithGraph(addGraph(
          tensorW(), bytesField(1, nodeWithAttribute(bytesField(22, bytesField(1, external))))))) ==
          OnnxScan::ExternalData,
      "external data in a sparse tensor attribute");

  // FunctionProto.node = 7, ModelProto.functions = 25.
  const std::string function = bytesField(7, nodeWithAttribute(bytesField(5, external)));
  expect(scanOnnx(cleanModel() + bytesField(25, function)) == OnnxScan::ExternalData,
         "external data in a function");
  // TrainingInfoProto.algorithm = 2, ModelProto.training_info = 20.
  expect(scanOnnx(cleanModel() + bytesField(20, bytesField(2, subgraph))) == OnnxScan::ExternalData,
         "external data in a training graph");
  // data_location without any external_data entry.
  expect(scanOnnx(modelWithGraph(addGraph(tensorW() + intField(14, 1)))) == OnnxScan::ExternalData,
         "data_location = EXTERNAL alone");
  // A second graph field is merged by protobuf: it must be scanned too.
  expect(scanOnnx(cleanModel() + bytesField(7, bytesField(5, external))) == OnnxScan::ExternalData,
         "external data in a repeated graph field");

  expect(scanOnnx("") == OnnxScan::Malformed, "empty input");
  expect(scanOnnx("this is not a model") == OnnxScan::Malformed, "text is not a model");
  const std::string clean = cleanModel();
  expect(scanOnnx(clean.substr(0, clean.size() - 5)) == OnnxScan::Malformed, "truncated model");
  expect(scanOnnx(bytesField(7, addGraph(tensorW()))) == OnnxScan::Malformed, "no ir_version");

  // Subgraphs nested deeper than the scanner follows.
  std::string nested = addGraph(external);
  for (int i = 0; i < 40; ++i) {
    nested = addGraph(tensorW(), bytesField(1, nodeWithAttribute(bytesField(6, nested))));
  }
  expect(scanOnnx(modelWithGraph(nested)) != OnnxScan::Clean,
         "nesting too deep to check is never clean");
}

void shaChecks() {
  using biopass::sha256Hex;
  expect(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
         "SHA-256 of the empty string");
  expect(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
         "SHA-256 of abc");
  expect(sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
             "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
         "SHA-256 of the two-block vector");
  expect(sha256Hex(std::string(1000000, 'a')) ==
             "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
         "SHA-256 of a million a");

  // Fed in odd pieces, across block boundaries.
  const std::string data(300, 'x');
  biopass::Sha256 pieces;
  pieces.update(data.data(), 1);
  pieces.update(data.data() + 1, 63);
  pieces.update(data.data() + 64, 65);
  pieces.update(data.data() + 129, 171);
  expect(pieces.hex() == sha256Hex(data), "SHA-256 in pieces equals one shot");

  using biopass::isSha256Hex;
  const std::string hex(64, 'a');
  expect(isSha256Hex(hex), "64 lowercase hex characters");
  expect(!isSha256Hex(std::string(64, 'A')), "uppercase is refused");
  expect(!isSha256Hex(hex.substr(1)), "63 characters is refused");
  expect(!isSha256Hex(hex + "a"), "65 characters is refused");
  expect(!isSha256Hex("../" + hex.substr(3)), "path characters are refused");
  expect(!isSha256Hex(std::string(63, 'a') + std::string(1, '\0')), "NUL is refused");
}

// The repo's models (Git LFS, so pointer files in a checkout without LFS).
void pinChecks(const std::string& models_dir) {
  static const struct {
    const char* id;
    const char* file;
  } kFiles[] = {{"yolov8n-face", "yolov8n-face.onnx"},
                {"edgeface-s-gamma-05", "edgeface_s_gamma_05.onnx"},
                {"edgeface-xs-gamma-06", "edgeface_xs_gamma_06.onnx"},
                {"mobilenetv3-antispoof", "mobilenetv3_antispoof.onnx"},
                {"minifas-v2", "minifas_v2.onnx"}};
  for (const auto& f : kFiles) {
    const biopass::BuiltinModel* pin = biopass::findBuiltinModel(f.id);
    expect(pin != nullptr, std::string("built-in table has ") + f.id);
    const std::string bytes = readFile(models_dir + "/" + f.file);
    if (pin == nullptr || bytes.size() < 4096) {
      std::printf("SKIP %s: model file not checked out\n", f.file);
      continue;
    }
    expect(biopass::sha256Hex(bytes) == pin->sha256, std::string(f.file) + " matches its pin");
    expect(scanOnnx(bytes) == OnnxScan::Clean, std::string(f.file) + " scans clean");
  }
  expect(biopass::findBuiltinModel("no-such-model") == nullptr, "unknown id is not built in");
}

}  // namespace

int main(int argc, char** argv) {
  scanChecks();
  shaChecks();
  if (argc > 1) {
    pinChecks(argv[1]);
  }
  return finish();
}
