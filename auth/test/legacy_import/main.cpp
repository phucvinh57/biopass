// Checks readLegacyData() (store/legacy_import.h): what `biopass-store
// import` takes from a Biopass 1.x home directory. Only a config the helper
// would accept and faces that decode are kept; a custom model turns face
// login off instead of being replaced by another model.

#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "auth_config.h"
#include "image_io.h"
#include "legacy_import.h"
#include "test_util.h"

using namespace testutil;
using biopass::LegacyRead;

namespace {

std::string replaceAll(std::string text, const std::string& from, const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
  return text;
}

std::string jpeg() {
  ImageRGB img(8, 8);
  std::vector<uint8_t> out;
  encodeJpeg(img, 90, out);
  return std::string(out.begin(), out.end());
}

bool hasWarning(const biopass::LegacyData& data, const std::string& part) {
  for (const std::string& w : data.warnings) {
    if (w.find(part) != std::string::npos) {
      return true;
    }
  }
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: legacy_import_test DEFAULTS_YAML\n");
    return 1;
  }
  // The app's defaults, plus the theme Biopass 1.x kept in config.yaml.
  const std::string defaults = readFile(argv[1]) + "appearance: dark\n";
  expect(defaults.find("schema_version:") != std::string::npos, "defaults.yaml is read");
  const std::string home = makeTempDir();
  const std::string config_dir = home + "/.config/com.ticklab.biopass";
  const std::string faces_dir = home + "/.local/share/com.ticklab.biopass/faces";
  const std::string mk = "mkdir -p '" + config_dir + "' '" + faces_dir + "'";
  expect(system(mk.c_str()) == 0, "create legacy directories");
  const uid_t uid = geteuid();
  const gid_t gid = getegid();
  biopass::LegacyData data;

  expect(biopass::readLegacyData(home, uid, gid, data) == LegacyRead::NoConfig, "no config.yaml");
  expect(biopass::readLegacyData("relative", uid, gid, data) == LegacyRead::Error,
         "home must be an absolute path");

  const std::string image = jpeg();
  expect(!image.empty(), "test image encodes");
  writeFile(config_dir + "/config.yaml", defaults);
  writeFile(faces_dir + "/face_1.jpg", image);
  writeFile(faces_dir + "/face_2.jpg", "not an image");
  writeFile(faces_dir + "/my face.jpg", image);
  writeFile(faces_dir + "/notes.txt", "ignored");
  expect(symlink((faces_dir + "/face_1.jpg").c_str(), (faces_dir + "/link.jpg").c_str()) == 0,
         "plant symlink");

  expect(biopass::readLegacyData(home, uid, gid, data) == LegacyRead::Ok, "valid legacy data");
  expect(data.config.find("appearance") == std::string::npos, "appearance is dropped");
  const auto parsed = biopass::parseConfig(data.config);
  expect(parsed && parsed->methods.face.enable &&
             parsed->methods.face.recognition.model_id == "edgeface-s-gamma-05",
         "the imported config parses and keeps its values");
  expect(data.faces.size() == 1 && data.faces[0].first == "face_1.jpg" &&
             data.faces[0].second == image,
         "only the decodable, plainly named, regular face is kept");
  expect(hasWarning(data, "face_2.jpg") && hasWarning(data, "my face.jpg") &&
             hasWarning(data, "link.jpg"),
         "skipped faces are reported");
  expect(!hasWarning(data, "threshold"), "defaults raise no threshold warning");

  std::string bad;
  expect(biopass::faceImagesDecode(data.faces, bad), "faceImagesDecode accepts a real image");
  expect(!biopass::faceImagesDecode({{"x.jpg", "junk"}}, bad) && bad == "x.jpg",
         "faceImagesDecode names the bad image");

  // Weaker than the defaults: imported as is, with a warning.
  writeFile(config_dir + "/config.yaml",
            replaceAll(defaults, "model_id: edgeface-s-gamma-05\n      threshold: 0.5",
                       "model_id: edgeface-s-gamma-05\n      threshold: 0.1"));
  expect(biopass::readLegacyData(home, uid, gid, data) == LegacyRead::Ok &&
             hasWarning(data, "recognition threshold"),
         "a low recognition threshold is reported");
  {
    const auto low = biopass::parseConfig(data.config);
    expect(low && low->methods.face.recognition.threshold < 0.2f, "and kept as the user set it");
  }

  // A custom model: face login off, built-in id back in place.
  writeFile(config_dir + "/config.yaml", replaceAll(defaults, "edgeface-s-gamma-05", "my-model"));
  expect(biopass::readLegacyData(home, uid, gid, data) == LegacyRead::Ok, "custom model config");
  {
    const auto custom = biopass::parseConfig(data.config);
    expect(custom && !custom->methods.face.enable &&
               custom->methods.face.recognition.model_id == "edgeface-s-gamma-05" &&
               custom->methods.face.detection.model_id == "yolov8n-face",
           "face login is off and the config names built-in models only");
    expect(hasWarning(data, "my-model"), "the custom model is reported");
  }

  writeFile(config_dir + "/config.yaml", "schema_version: 1\n");
  expect(biopass::readLegacyData(home, uid, gid, data) == LegacyRead::BadConfig,
         "config of another schema version");
  writeFile(config_dir + "/config.yaml", "{not yaml");
  expect(biopass::readLegacyData(home, uid, gid, data) == LegacyRead::BadConfig,
         "config that is not YAML");

  // A symlinked config is not followed.
  unlink((config_dir + "/config.yaml").c_str());
  writeFile(home + "/real.yaml", defaults);
  expect(symlink((home + "/real.yaml").c_str(), (config_dir + "/config.yaml").c_str()) == 0,
         "plant symlink");
  expect(biopass::readLegacyData(home, uid, gid, data) == LegacyRead::NoConfig,
         "symlinked config.yaml is not followed");

  const std::string cleanup = "rm -rf '" + home + "'";
  if (system(cleanup.c_str()) != 0) {
    std::printf("cleanup failed\n");
  }
  return finish();
}
