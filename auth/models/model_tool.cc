// biopass-models: the only writer of the shared model store
// /var/lib/biopass/models (docs/Data.md). The root helper loads models from
// there and nowhere else, so everything is checked before it is stored.
//
//   install                     models on stdin (core/store_request.h): each
//                               must hash to the name it is sent under and be
//                               an ONNX model without external data
//   remove SHA256               delete one model
//   install-builtin --from-user UID DIR
//                               install the files in DIR, read as that user,
//                               whose hash is a built-in model's
//                               (core/builtin_models.h); used by
//                               biopass-migrate
//
// install and remove run as `pkexec biopass-models <cmd>` from the Biopass
// app (the polkit action asks for an administrator) or under sudo.
// install-builtin runs as root without pkexec only.
// Exit codes: models_exit.h.

#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "builtin_models.h"
#include "fs_user.h"
#include "model_store.h"
#include "models_exit.h"
#include "onnx_scan.h"
#include "pkexec_uid.h"
#include "secure_dir.h"
#include "sha256.h"
#include "store_request.h"

namespace {

using biopass::ModelsExit;

// Covers a slow pipe from the app; the app has the bytes before it starts us.
constexpr auto kStdinTimeout = std::chrono::seconds(300);

int fail(ModelsExit code, const char* message) {
  std::fprintf(stderr, "biopass-models: %s\n", message);
  return biopass::modelsExitCode(code);
}

// Checks one model and stores it. `sha256` is already known to be 64
// lowercase hex characters.
ModelsExit installOne(const biopass::StoreRoot& root, const std::string& sha256,
                      const std::string& bytes) {
  if (biopass::sha256Hex(bytes) != sha256) {
    return ModelsExit::HashMismatch;
  }
  if (biopass::scanOnnx(bytes) != biopass::OnnxScan::Clean) {
    return ModelsExit::InvalidModel;
  }
  switch (biopass::installStoreModel(root, sha256, bytes)) {
    case biopass::StoreWrite::Ok:
      return ModelsExit::Ok;
    case biopass::StoreWrite::Unsafe:
      return ModelsExit::StoreUnsafe;
    case biopass::StoreWrite::Error:
      break;
  }
  return ModelsExit::StorageError;
}

const char* describe(ModelsExit code) {
  switch (code) {
    case ModelsExit::HashMismatch:
      return "a model does not match its SHA-256";
    case ModelsExit::InvalidModel:
      return "not an ONNX model, or it keeps data in another file";
    case ModelsExit::StoreUnsafe:
      return "/var/lib/biopass/models has unsafe ownership or permissions";
    default:
      return "could not write /var/lib/biopass/models";
  }
}

int install() {
  biopass::FramedReader in(
      STDIN_FILENO, biopass::kMaxModelsPerRequest * (biopass::kMaxModelBytes + 512), kStdinTimeout);
  if (!biopass::readModelsHeader(in)) {
    return fail(ModelsExit::BadInput, "malformed request");
  }
  const biopass::StoreRoot root;
  size_t count = 0;
  for (;;) {
    std::string sha256;
    std::string bytes;
    switch (biopass::readModelRecord(in, sha256, bytes)) {
      case biopass::ModelRecord::Bad:
        return fail(ModelsExit::BadInput, "malformed request");
      case biopass::ModelRecord::End:
        if (count == 0) {
          return fail(ModelsExit::BadInput, "no model in the request");
        }
        return biopass::modelsExitCode(ModelsExit::Ok);
      case biopass::ModelRecord::Model:
        break;
    }
    if (++count > biopass::kMaxModelsPerRequest) {
      return fail(ModelsExit::BadInput, "too many models in one request");
    }
    const ModelsExit result = installOne(root, sha256, bytes);
    if (result != ModelsExit::Ok) {
      return fail(result, describe(result));
    }
  }
}

int removeModel(const char* sha256) {
  if (!biopass::isSha256Hex(sha256)) {
    return fail(ModelsExit::Usage, "SHA256 must be 64 lowercase hex characters");
  }
  switch (biopass::removeStoreModel(biopass::StoreRoot{}, sha256)) {
    case biopass::StoreWrite::Ok:
      return biopass::modelsExitCode(ModelsExit::Ok);
    case biopass::StoreWrite::Unsafe:
      return fail(ModelsExit::StoreUnsafe, describe(ModelsExit::StoreUnsafe));
    case biopass::StoreWrite::Error:
      break;
  }
  return fail(ModelsExit::StorageError, "could not delete the model");
}

// Reads the regular file `name` in `dir` (at most kMaxModelBytes) without
// following a symlink. The caller holds a ScopedFsUser.
bool readUserModel(int dir, const char* name, std::string& out) {
  biopass::UniqueFd file(
      openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC));
  struct stat st{};
  if (!file.ok() || fstat(file.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
      static_cast<size_t>(st.st_size) > biopass::kMaxModelBytes) {
    return false;
  }
  return biopass::readAllFd(file.get(), biopass::kMaxModelBytes, out);
}

int installBuiltin(const char* uid_text, const char* dir_path) {
  // Same strict parser as PKEXEC_UID: a regular user's uid, never root.
  const std::optional<uid_t> uid = biopass::parsePkexecUid(uid_text);
  if (!uid || dir_path[0] != '/') {
    return fail(ModelsExit::Usage, "UID must be a regular user's uid and DIR an absolute path");
  }
  std::vector<char> buf(16384);
  struct passwd pw{};
  struct passwd* found = nullptr;
  if (getpwuid_r(*uid, &pw, buf.data(), buf.size(), &found) != 0 || found == nullptr) {
    return fail(ModelsExit::BadInput, "unknown user");
  }

  // Everything in the user's directory is read with the user's permissions.
  // Only content whose hash is a built-in model's is kept, so nothing the
  // user (or anyone who wrote there) put in can reach the store.
  std::vector<std::pair<std::string, std::string>> found_models;
  {
    biopass::ScopedFsUser as_user(pw.pw_uid, pw.pw_gid);
    if (!as_user.ok()) {
      return fail(ModelsExit::StorageError, "could not switch to the user");
    }
    biopass::UniqueFd dir(open(dir_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (!dir.ok()) {
      std::printf("no models directory at %s\n", dir_path);
      return biopass::modelsExitCode(ModelsExit::Ok);
    }
    const int dup_fd = dup(dir.get());
    DIR* d = dup_fd >= 0 ? fdopendir(dup_fd) : nullptr;
    if (d == nullptr) {
      if (dup_fd >= 0) {
        close(dup_fd);
      }
      return fail(ModelsExit::StorageError, "could not list the models directory");
    }
    size_t seen = 0;
    while (const struct dirent* entry = readdir(d)) {
      const std::string name = entry->d_name;
      if (name.size() < 6 || name.substr(name.size() - 5) != ".onnx" || ++seen > 64) {
        continue;
      }
      std::string bytes;
      if (!readUserModel(dir.get(), entry->d_name, bytes)) {
        continue;
      }
      const std::string sha256 = biopass::sha256Hex(bytes);
      if (biopass::findBuiltinModelBySha256(sha256) == nullptr) {
        std::printf("skipped %s: not a built-in model\n", name.c_str());
        continue;
      }
      found_models.emplace_back(sha256, std::move(bytes));
    }
    closedir(d);
  }

  const biopass::StoreRoot root;
  for (const auto& [sha256, bytes] : found_models) {
    const ModelsExit result = installOne(root, sha256, bytes);
    if (result != ModelsExit::Ok) {
      return fail(result, describe(result));
    }
    std::printf("installed %s (%s)\n",
                std::string(biopass::findBuiltinModelBySha256(sha256)->id).c_str(), sha256.c_str());
  }
  return biopass::modelsExitCode(ModelsExit::Ok);
}

}  // namespace

int main(int argc, char** argv) {
  umask(022);
  static constexpr char kUsage[] =
      "usage: biopass-models install | remove SHA256 | install-builtin --from-user UID DIR";
  if (argc < 2) {
    return fail(ModelsExit::Usage, kUsage);
  }
  const std::string cmd = argv[1];
  const bool is_install = cmd == "install" && argc == 2;
  const bool is_remove = cmd == "remove" && argc == 3;
  const bool is_builtin =
      cmd == "install-builtin" && argc == 5 && strcmp(argv[2], "--from-user") == 0;
  if (!is_install && !is_remove && !is_builtin) {
    return fail(ModelsExit::Usage, kUsage);
  }

  // Root only: through pkexec (the polkit action asks for an administrator)
  // or sudo. Nothing here depends on who asked, so PKEXEC_UID is not used.
  if (getuid() != 0 || geteuid() != 0) {
    return fail(ModelsExit::NotAuthorized, "run through pkexec or sudo");
  }
  // Root's supplementary groups must not help while reading as a user.
  if (setgroups(0, nullptr) != 0) {
    return fail(ModelsExit::NotAuthorized, "could not drop supplementary groups");
  }

  if (is_builtin) {
    // It reads a directory named on the command line: not for pkexec callers.
    if (getenv("PKEXEC_UID") != nullptr) {
      return fail(ModelsExit::NotAuthorized, "install-builtin does not run through pkexec");
    }
    return installBuiltin(argv[3], argv[4]);
  }
  return is_install ? install() : removeModel(argv[2]);
}
