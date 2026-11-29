// Golden test against the app (app/src-tauri/src/models.rs), which writes
// auth/test/config/builtin_models.yaml from its KNOWN_MODELS (its tests fail
// when the file is out of date): the helper's kBuiltinModels
// (core/builtin_models.h) must be the same models, in the same order, with
// the same pins. Exits non-zero on any failure.

#include <yaml-cpp/yaml.h>

#include <iterator>
#include <string>

#include "builtin_models.h"
#include "sha256.h"
#include "test_util.h"
#include "user_models.h"

using namespace testutil;

int main() {
  YAML::Node doc;
  try {
    doc = YAML::LoadFile(BUILTIN_MODELS_FILE);
  } catch (const YAML::Exception& e) {
    expect(false, std::string("load builtin_models.yaml: ") + e.what());
    return finish();
  }
  expect(doc.IsSequence() && doc.size() == std::size(biopass::kBuiltinModels),
         "the app and the helper have the same number of built-in models");
  if (!doc.IsSequence()) {
    return finish();
  }

  size_t i = 0;
  for (const biopass::BuiltinModel& model : biopass::kBuiltinModels) {
    const std::string id(model.id);
    expect(biopass::isModelId(id), id + ": a valid model id");
    expect(biopass::isSha256Hex(std::string(model.sha256)), id + ": a valid sha256");
    expect(biopass::findBuiltinModel(model.id) == &model, id + ": found by id");
    expect(biopass::findBuiltinModelBySha256(model.sha256) == &model, id + ": found by sha256");
    if (i >= doc.size()) {
      continue;
    }
    const YAML::Node entry = doc[i++];
    const YAML::Node arch = entry["architecture"];
    expect(entry["id"].as<std::string>("") == model.id, id + ": same id as the app");
    expect(entry["task"].as<std::string>("") == model.task, id + ": same task");
    expect(
        (arch && !arch.IsNull() ? arch.as<std::string>("") : std::string()) == model.architecture,
        id + ": same architecture");
    expect(entry["sha256"].as<std::string>("") == model.sha256, id + ": same sha256");
  }
  return finish();
}
