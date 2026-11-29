#pragma once

#include <sys/types.h>

#include <string>
#include <utility>
#include <vector>

#include "user_store.h"

namespace biopass {

// Biopass 1.x kept a user's data in their home:
//   <home>/.config/com.ticklab.biopass/config.yaml
//   <home>/.local/share/com.ticklab.biopass/faces/*
// `biopass-store import` copies it into the root-owned store once, on the
// user's or an administrator's request (biopass-migrate).

struct LegacyData {
  // config.yaml without the app-only `appearance` key.
  std::string config;
  std::vector<std::pair<std::string, std::string>> faces;
  // One line each, for the person running the import.
  std::vector<std::string> warnings;
};

enum class LegacyRead {
  Ok,
  NoConfig,   // no config.yaml: nothing to import
  BadConfig,  // config.yaml is not one parseConfig() accepts
  Error,
};

// Reads the legacy files as the user (fs_user.h), never following a symlink
// at the last path component, and keeps what the store would accept:
// - the config must pass parseConfig();
// - face login is turned off when the config names a model that is not
//   built in: custom models are not imported, and running with another model
//   at the same threshold would not be the check the user set up;
// - faces are kept when their name passes isFaceName() and the image
//   decodes, at most kMaxFaces of them.
// Nothing here writes anything.
LegacyRead readLegacyData(const std::string& home, uid_t uid, gid_t gid, LegacyData& out);

// True when every image in `faces` decodes. `bad` names the first that does
// not.
bool faceImagesDecode(const std::vector<std::pair<std::string, std::string>>& faces,
                      std::string& bad);

}  // namespace biopass
