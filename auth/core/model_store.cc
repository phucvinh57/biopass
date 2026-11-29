#include "model_store.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ctime>

#include "onnx_scan.h"
#include "secure_dir.h"
#include "sha256.h"

namespace biopass {

namespace {

constexpr mode_t kNoGroupOtherWrite = S_IWGRP | S_IWOTH;
// A temp file this old belongs to an install that died.
constexpr time_t kStaleTempSeconds = 600;

int openModelsDir(const StoreRoot& root, bool create) {
  // <rel> and <rel>/models may be created; what is above them must exist.
  return openOwnedPath(root.base, root.rel + "/models", root.owner, create ? 2 : 0, 0755);
}

void sweepStaleTemps(int dir) {
  const int dup_fd = dup(dir);
  if (dup_fd < 0) {
    return;
  }
  DIR* d = fdopendir(dup_fd);
  if (d == nullptr) {
    close(dup_fd);
    return;
  }
  const time_t now = time(nullptr);
  while (const struct dirent* entry = readdir(d)) {
    const std::string_view name = entry->d_name;
    if (name.size() < 5 || name[0] != '.' || name.substr(name.size() - 4) != ".tmp") {
      continue;
    }
    struct stat st{};
    if (fstatat(dir, entry->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
        now - st.st_mtime > kStaleTempSeconds) {
      unlinkat(dir, entry->d_name, 0);
    }
  }
  closedir(d);
}

}  // namespace

std::string modelFileName(std::string_view sha256) {
  if (!isSha256Hex(sha256)) {
    return {};
  }
  return std::string(sha256) + ".onnx";
}

StoreRead readStoreModel(const StoreRoot& root, std::string_view sha256, std::string& out) {
  out.clear();
  const std::string name = modelFileName(sha256);
  if (name.empty()) {
    return StoreRead::Invalid;
  }
  UniqueFd dir(openModelsDir(root, /*create=*/false));
  if (!dir.ok()) {
    return errno == ENOENT  ? StoreRead::NotFound
           : errno == EPERM ? StoreRead::Unsafe
                            : StoreRead::Error;
  }
  UniqueFd file(openOwnedFile(dir.get(), name, root.owner, kNoGroupOtherWrite, kMaxModelBytes));
  if (!file.ok()) {
    return errno == ENOENT  ? StoreRead::NotFound
           : errno == EPERM ? StoreRead::Unsafe
           : errno == EFBIG ? StoreRead::Invalid
                            : StoreRead::Error;
  }
  if (!readAllFd(file.get(), kMaxModelBytes, out)) {
    return StoreRead::Error;
  }
  if (scanOnnx(out) != OnnxScan::Clean) {
    out.clear();
    return StoreRead::Invalid;
  }
  return StoreRead::Ok;
}

bool storeHasModel(const StoreRoot& root, std::string_view sha256) {
  const std::string name = modelFileName(sha256);
  if (name.empty()) {
    return false;
  }
  UniqueFd dir(openModelsDir(root, /*create=*/false));
  if (!dir.ok()) {
    return false;
  }
  UniqueFd file(openOwnedFile(dir.get(), name, root.owner, kNoGroupOtherWrite, kMaxModelBytes));
  return file.ok();
}

StoreWrite installStoreModel(const StoreRoot& root, std::string_view sha256,
                             std::string_view bytes) {
  const std::string name = modelFileName(sha256);
  if (name.empty() || bytes.empty() || bytes.size() > kMaxModelBytes) {
    return StoreWrite::Error;
  }
  UniqueFd dir(openModelsDir(root, /*create=*/true));
  if (!dir.ok()) {
    return errno == EPERM ? StoreWrite::Unsafe : StoreWrite::Error;
  }
  sweepStaleTemps(dir.get());
  {
    UniqueFd existing(
        openOwnedFile(dir.get(), name, root.owner, kNoGroupOtherWrite, kMaxModelBytes));
    if (existing.ok()) {
      return StoreWrite::Ok;
    }
    if (errno != ENOENT) {
      // Something unsafe holds the name: replace it below.
      unlinkat(dir.get(), name.c_str(), 0);
    }
  }

  const std::string tmp = "." + std::string(sha256) + "." + std::to_string(getpid()) + ".tmp";
  UniqueFd file(
      openat(dir.get(), tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
  if (!file.ok()) {
    return StoreWrite::Error;
  }
  if (!writeAllFd(file.get(), bytes.data(), bytes.size()) || fchmod(file.get(), 0644) != 0 ||
      fsync(file.get()) != 0) {
    unlinkat(dir.get(), tmp.c_str(), 0);
    return StoreWrite::Error;
  }
  file.reset();
  if (renameat(dir.get(), tmp.c_str(), dir.get(), name.c_str()) != 0) {
    unlinkat(dir.get(), tmp.c_str(), 0);
    return StoreWrite::Error;
  }
  fsync(dir.get());
  return StoreWrite::Ok;
}

StoreWrite removeStoreModel(const StoreRoot& root, std::string_view sha256) {
  const std::string name = modelFileName(sha256);
  if (name.empty()) {
    return StoreWrite::Error;
  }
  UniqueFd dir(openModelsDir(root, /*create=*/false));
  if (!dir.ok()) {
    return errno == ENOENT  ? StoreWrite::Ok
           : errno == EPERM ? StoreWrite::Unsafe
                            : StoreWrite::Error;
  }
  if (unlinkat(dir.get(), name.c_str(), 0) != 0 && errno != ENOENT) {
    return StoreWrite::Error;
  }
  fsync(dir.get());
  return StoreWrite::Ok;
}

}  // namespace biopass
