#include "legacy_import.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <optional>

#include "auth_config.h"
#include "builtin_models.h"
#include "fs_user.h"
#include "image_io.h"
#include "secure_dir.h"

namespace biopass {

namespace {

constexpr int kOpenFlags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC;

// A regular file of 1..max bytes behind `fd`.
std::optional<std::string> readRegular(UniqueFd fd, size_t max) {
  struct stat st{};
  std::string out;
  if (!fd.ok() || fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
      static_cast<size_t>(st.st_size) > max || !readAllFd(fd.get(), max, out)) {
    return std::nullopt;
  }
  return out;
}

void readFaces(const std::string& dir_path, LegacyData& out) {
  UniqueFd dir(open(dir_path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (!dir.ok()) {
    return;
  }
  const int dup_fd = dup(dir.get());
  DIR* d = dup_fd >= 0 ? fdopendir(dup_fd) : nullptr;
  if (d == nullptr) {
    if (dup_fd >= 0) {
      close(dup_fd);
    }
    return;
  }
  std::vector<std::string> names;
  while (const struct dirent* entry = readdir(d)) {
    const std::string name = entry->d_name;
    if (!hasImageExtension(name)) {
      continue;
    }
    if (!isFaceName(name)) {
      out.warnings.push_back("face '" + name + "' skipped: unsupported file name");
      continue;
    }
    if (names.size() < 4 * kMaxFaces) {
      names.push_back(name);
    }
  }
  closedir(d);
  std::sort(names.begin(), names.end());

  for (const std::string& name : names) {
    if (out.faces.size() == kMaxFaces) {
      out.warnings.push_back("more than " + std::to_string(kMaxFaces) +
                             " faces: the rest were skipped");
      break;
    }
    std::optional<std::string> bytes =
        readRegular(UniqueFd(openat(dir.get(), name.c_str(), kOpenFlags)), kMaxFaceBytes);
    if (!bytes || decodeImage(*bytes).empty()) {
      out.warnings.push_back("face '" + name + "' skipped: not a readable image");
      continue;
    }
    out.faces.emplace_back(name, std::move(*bytes));
  }
}

}  // namespace

bool faceImagesDecode(const std::vector<std::pair<std::string, std::string>>& faces,
                      std::string& bad) {
  for (const auto& [name, bytes] : faces) {
    if (decodeImage(bytes).empty()) {
      bad = name;
      return false;
    }
  }
  return true;
}

LegacyRead readLegacyData(const std::string& home, uid_t uid, gid_t gid, LegacyData& out) {
  out = LegacyData{};
  if (home.empty() || home[0] != '/') {
    return LegacyRead::Error;
  }
  std::optional<std::string> text;
  {
    ScopedFsUser as_user(uid, gid);
    if (!as_user.ok()) {
      return LegacyRead::Error;
    }
    const std::string config_path = home + "/.config/com.ticklab.biopass/config.yaml";
    text = readRegular(UniqueFd(open(config_path.c_str(), kOpenFlags)), kMaxStoreConfigBytes);
    if (!text) {
      return LegacyRead::NoConfig;
    }
    readFaces(home + "/.local/share/com.ticklab.biopass/faces", out);
  }

  const std::optional<BiopassConfig> parsed = parseConfig(*text);
  if (!parsed) {
    return LegacyRead::BadConfig;
  }
  try {
    YAML::Node doc = YAML::Load(*text);
    doc.remove("appearance");

    const FaceMethodConfig& face = parsed->methods.face;
    std::vector<std::string> custom;
    for (const std::string* id : {&face.detection.model_id, &face.recognition.model_id,
                                  &face.anti_spoofing.model.model_id}) {
      if (!id->empty() && findBuiltinModel(*id) == nullptr) {
        custom.push_back(*id);
      }
    }
    if (!custom.empty()) {
      // Back to the built-in ids so the config is valid, with face off: the
      // user re-adds the model in the app and turns face on again.
      YAML::Node face_node = doc["methods"]["face"];
      face_node["enable"] = false;
      if (findBuiltinModel(face.detection.model_id) == nullptr) {
        face_node["detection"]["model_id"] = "yolov8n-face";
      }
      if (findBuiltinModel(face.recognition.model_id) == nullptr) {
        face_node["recognition"]["model_id"] = "edgeface-s-gamma-05";
      }
      if (findBuiltinModel(face.anti_spoofing.model.model_id) == nullptr) {
        face_node["anti_spoofing"]["model"]["model_id"] = "mobilenetv3-antispoof";
      }
      for (const std::string& id : custom) {
        out.warnings.push_back("custom model '" + id +
                               "' was not imported: face login is turned off. Add the model "
                               "again in the Biopass app, select it and turn face login on.");
      }
    }

    const FaceMethodConfig defaults;
    if (face.enable && custom.empty()) {
      if (face.recognition.threshold < defaults.recognition.threshold) {
        out.warnings.push_back("recognition threshold " +
                               std::to_string(face.recognition.threshold) +
                               " is lower (less strict) than the default " +
                               std::to_string(defaults.recognition.threshold));
      }
      if (face.detection.threshold < defaults.detection.threshold) {
        out.warnings.push_back("detection threshold " + std::to_string(face.detection.threshold) +
                               " is lower than the default " +
                               std::to_string(defaults.detection.threshold));
      }
      if (face.anti_spoofing.enable &&
          face.anti_spoofing.model.threshold < defaults.anti_spoofing.model.threshold) {
        out.warnings.push_back("anti-spoofing threshold " +
                               std::to_string(face.anti_spoofing.model.threshold) +
                               " is lower (less strict) than the default " +
                               std::to_string(defaults.anti_spoofing.model.threshold));
      }
    }

    YAML::Emitter emitter;
    emitter << doc;
    out.config = std::string(emitter.c_str()) + "\n";
  } catch (const YAML::Exception&) {
    return LegacyRead::BadConfig;
  }
  // What goes into the store must be what the helper will accept.
  if (!parseConfig(out.config)) {
    return LegacyRead::BadConfig;
  }
  return LegacyRead::Ok;
}

}  // namespace biopass
