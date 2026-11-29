#include "debug_image_io.h"

#include <spdlog/spdlog.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image_io.h"
#include "secure_dir.h"
#include "user_log.h"
#include "user_paths.h"

namespace biopass {

void saveFailedFace(const std::string& username, const ImageRGB& face, const std::string& reason) {
  const std::optional<UserPaths> user = resolveUser(username);
  if (!user) {
    return;
  }
  // Root-owned, under /var/log/biopass: nothing on the way is the user's to
  // replace with a symlink.
  const LogRoot root;
  UniqueFd dir(openUserLogDir(root, user->uid, "debugs"));
  std::vector<uint8_t> jpeg;
  if (!dir.ok() || !encodeJpeg(face, 95, jpeg)) {
    return;
  }
  auto now = std::chrono::system_clock::now().time_since_epoch();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
  const std::string name = reason + "." + std::to_string(ms) + ".jpg";
  if (!writeLogFile(dir.get(), name, jpeg.data(), jpeg.size(), root.owner, user->uid)) {
    spdlog::error("FaceAuth: Could not save failed face {}", name);
  }
}

}  // namespace biopass
