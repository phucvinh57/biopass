#include "user_store.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <set>

#include "auth_config.h"
#include "user_models.h"
#include "user_paths.h"

namespace biopass {

namespace {

constexpr mode_t kNoGroupOtherWrite = S_IWGRP | S_IWOTH;
constexpr size_t kMaxMetaBytes = 64 << 10;
constexpr char kMetaFile[] = "meta.yaml";
constexpr char kConfigFile[] = "config.yaml";
constexpr char kModelsFile[] = "models.yaml";
constexpr char kFacesDir[] = "faces";

std::optional<std::string> readOwned(int dir, const std::string& name, uid_t owner, size_t max) {
  UniqueFd file(openOwnedFile(dir, name, owner, kNoGroupOtherWrite, max));
  std::string out;
  if (!file.ok() || !readAllFd(file.get(), max, out)) {
    return std::nullopt;
  }
  return out;
}

std::optional<StoreMeta> parseMeta(const std::string& text) {
  try {
    const YAML::Node doc = YAML::Load(text);
    if (!doc.IsMap() || !doc["schema_version"] ||
        doc["schema_version"].as<int>() != kStoreSchemaVersion) {
      return std::nullopt;
    }
    StoreMeta meta;
    meta.uid = static_cast<uid_t>(doc["uid"].as<uint64_t>());
    meta.username = doc["username"].as<std::string>();
    meta.generation = doc["generation"].as<uint64_t>();
    if (meta.username.empty() || meta.generation == 0) {
      return std::nullopt;
    }
    return meta;
  } catch (const YAML::Exception&) {
    return std::nullopt;
  }
}

std::string emitMeta(const StoreMeta& meta) {
  YAML::Emitter out;
  out << YAML::BeginMap;
  out << YAML::Key << "schema_version" << YAML::Value << kStoreSchemaVersion;
  out << YAML::Key << "uid" << YAML::Value << static_cast<uint64_t>(meta.uid);
  out << YAML::Key << "username" << YAML::Value << YAML::DoubleQuoted << meta.username;
  out << YAML::Key << "generation" << YAML::Value << meta.generation;
  out << YAML::EndMap;
  return std::string(out.c_str()) + "\n";
}

// Names in `dir` that pass isFaceName(). False when the directory holds more
// than kMaxFaces of them.
bool listFaces(int dir, std::vector<std::string>& out) {
  out.clear();
  const int dup_fd = dup(dir);
  if (dup_fd < 0) {
    return false;
  }
  DIR* d = fdopendir(dup_fd);
  if (d == nullptr) {
    close(dup_fd);
    return false;
  }
  rewinddir(d);
  bool ok = true;
  while (const struct dirent* entry = readdir(d)) {
    const std::string name = entry->d_name;
    if (!isFaceName(name)) {
      continue;
    }
    if (out.size() == kMaxFaces) {
      ok = false;
      break;
    }
    out.push_back(name);
  }
  closedir(d);
  if (!ok) {
    out.clear();
  }
  std::sort(out.begin(), out.end());
  return ok;
}

// Removes `name` under `parent`: a file, or a directory tree at most `depth`
// levels deep. Never follows a symlink. True when nothing is left.
bool removeTree(int parent, const std::string& name, int depth = 2) {
  if (unlinkat(parent, name.c_str(), 0) == 0 || errno == ENOENT) {
    return true;
  }
  UniqueFd dir(openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (!dir.ok()) {
    return false;
  }
  std::vector<std::string> entries;
  const int dup_fd = dup(dir.get());
  DIR* d = dup_fd >= 0 ? fdopendir(dup_fd) : nullptr;
  if (d == nullptr) {
    if (dup_fd >= 0) {
      close(dup_fd);
    }
    return false;
  }
  while (const struct dirent* entry = readdir(d)) {
    const std::string child = entry->d_name;
    if (child != "." && child != "..") {
      entries.push_back(child);
    }
  }
  closedir(d);
  for (const std::string& child : entries) {
    if (unlinkat(dir.get(), child.c_str(), 0) == 0) {
      continue;
    }
    if (depth <= 0 || !removeTree(dir.get(), child, depth - 1)) {
      return false;
    }
  }
  return unlinkat(parent, name.c_str(), AT_REMOVEDIR) == 0;
}

// Creates `name` in `dir` with `bytes`, owned by `owner` and readable by
// `reader`, synced. The name must not exist.
bool writeNew(int dir, const std::string& name, const std::string& bytes, uid_t owner,
              uid_t reader) {
  UniqueFd file(
      openat(dir, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
  return file.ok() && writeAllFd(file.get(), bytes.data(), bytes.size()) &&
         makeReadableBy(file.get(), owner, reader, /*is_dir=*/false) && fsync(file.get()) == 0;
}

int makeDir(int parent, const std::string& name, uid_t owner, uid_t reader) {
  if (mkdirat(parent, name.c_str(), 0700) != 0) {
    return -1;
  }
  UniqueFd dir(openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (!dir.ok() || !makeReadableBy(dir.get(), owner, reader, /*is_dir=*/true)) {
    return -1;
  }
  return dir.release();
}

// <root>/users, created 0711 when asked.
int openUsersDir(const StoreRoot& root, bool create) {
  UniqueFd base(openOwnedPath(root.base, root.rel, root.owner, create ? 1 : 0, 0755));
  if (!base.ok()) {
    return -1;
  }
  return openDirAt(base.get(), "users", create, 0711, root.owner);
}

// <root>/users for passing through to one user's dir. It is 0711, so a
// helper run as the user (a lock screen) may search it but not read it: open
// it with O_PATH. Root tools that list, lock or fsync it use openUsersDir().
int openUsersDirForTraversal(const StoreRoot& root) {
  UniqueFd base(openOwnedPath(root.base, root.rel, root.owner, 0, 0755));
  if (!base.ok()) {
    return -1;
  }
  return openDirPathAt(base.get(), "users", root.owner);
}

StoreState stateFromErrno() {
  return errno == ENOENT  ? StoreState::Absent
         : errno == EPERM ? StoreState::Unsafe
                          : StoreState::Error;
}

StoreState openUserDirAt(int users, uid_t owner, uid_t uid, UniqueFd& dir, StoreMeta& meta) {
  UniqueFd fd(openDirAt(users, std::to_string(uid), /*create=*/false, 0750, owner));
  if (!fd.ok()) {
    return stateFromErrno();
  }
  UniqueFd file(openOwnedFile(fd.get(), kMetaFile, owner, kNoGroupOtherWrite, kMaxMetaBytes));
  if (!file.ok()) {
    return errno == EPERM ? StoreState::Unsafe : StoreState::Error;
  }
  std::string text;
  if (!readAllFd(file.get(), kMaxMetaBytes, text)) {
    return StoreState::Error;
  }
  const std::optional<StoreMeta> parsed = parseMeta(text);
  if (!parsed || parsed->uid != uid) {
    return StoreState::Error;
  }
  meta = *parsed;
  dir = std::move(fd);
  return StoreState::Ok;
}

// Whether every model the config names is known. An empty id is "not set".
bool modelsResolve(const BiopassConfig& config, const UserModels& models) {
  const FaceMethodConfig& face = config.methods.face;
  for (const std::string* id :
       {&face.detection.model_id, &face.recognition.model_id, &face.anti_spoofing.model.model_id}) {
    if (!id->empty() && !models.resolve(*id)) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool isFaceName(const std::string& name) {
  if (name.empty() || name.size() > 64 || name[0] == '.') {
    return false;
  }
  for (const char c : name) {
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
          c == '.' || c == '-')) {
      return false;
    }
  }
  return hasImageExtension(name);
}

StoreState openUserStoreDir(const StoreRoot& root, uid_t uid, UniqueFd& dir, StoreMeta& meta) {
  UniqueFd users(openUsersDirForTraversal(root));
  if (!users.ok()) {
    return stateFromErrno();
  }
  return openUserDirAt(users.get(), root.owner, uid, dir, meta);
}

std::optional<UserStore> UserStore::open(const std::string& username, const StoreRoot& root) {
  const std::optional<UserPaths> user = resolveUser(username);
  if (!user) {
    return std::nullopt;
  }
  UniqueFd dir;
  StoreMeta meta;
  if (openUserStoreDir(root, user->uid, dir, meta) != StoreState::Ok || meta.username != username) {
    return std::nullopt;
  }
  return UserStore(std::move(dir), std::move(meta), root.owner);
}

std::optional<std::string> UserStore::readFile(const std::string& name, size_t max_bytes) const {
  if (name.empty() || name.find('/') != std::string::npos || name[0] == '.') {
    return std::nullopt;
  }
  return readOwned(dir_.get(), name, owner_, max_bytes);
}

std::vector<std::string> UserStore::faceNames() const {
  std::vector<std::string> names;
  UniqueFd faces(openDirAt(dir_.get(), kFacesDir, /*create=*/false, 0750, owner_));
  if (faces.ok()) {
    listFaces(faces.get(), names);
  }
  return names;
}

std::optional<std::string> UserStore::readFace(const std::string& name) const {
  if (!isFaceName(name)) {
    return std::nullopt;
  }
  UniqueFd faces(openDirAt(dir_.get(), kFacesDir, /*create=*/false, 0750, owner_));
  if (!faces.ok()) {
    return std::nullopt;
  }
  return readOwned(faces.get(), name, owner_, kMaxFaceBytes);
}

ApplyResult applyStoreChange(const StoreRoot& root, const StoreUser& user,
                             const StoreChange& change) {
  // Everything that needs no store access first.
  std::set<std::string> added;
  for (const auto& [name, bytes] : change.add_faces) {
    if (!isFaceName(name) || bytes.empty() || bytes.size() > kMaxFaceBytes ||
        !added.insert(name).second) {
      return ApplyResult::BadInput;
    }
  }
  const std::set<std::string> removed(change.remove_faces.begin(), change.remove_faces.end());
  for (const std::string& name : removed) {
    if (!isFaceName(name) || added.count(name) != 0) {
      return ApplyResult::BadInput;
    }
  }
  if (user.username.empty() || (change.config && change.config->size() > kMaxStoreConfigBytes) ||
      (change.models && change.models->size() > kMaxModelsYamlBytes)) {
    return ApplyResult::BadInput;
  }

  UniqueFd users(openUsersDir(root, /*create=*/true));
  if (!users.ok()) {
    return errno == EPERM ? ApplyResult::Unsafe : ApplyResult::StorageError;
  }
  UniqueFd lock(openat(users.get(), ".lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600));
  if (!lock.ok() || flock(lock.get(), LOCK_EX) != 0) {
    return ApplyResult::StorageError;
  }

  UniqueFd old_dir;
  StoreMeta old_meta;
  StoreState state = openUserDirAt(users.get(), root.owner, user.uid, old_dir, old_meta);
  if (state == StoreState::Unsafe) {
    return ApplyResult::Unsafe;
  }
  bool discard_old = false;
  if (state == StoreState::Ok && old_meta.username != user.username) {
    if (!change.replace_stale) {
      return ApplyResult::StaleOwner;
    }
    discard_old = true;
  } else if (state == StoreState::Error) {
    // A broken store can only be replaced as a whole.
    if (!change.replace_stale) {
      return ApplyResult::StaleOwner;
    }
    discard_old = true;
  } else if (state == StoreState::Ok && change.replace_stale) {
    // The account cannot read its own store (its ACL entry was lost, say), so it
    // has nothing to merge with and starts over.
    discard_old = true;
  }
  const bool have_old = state == StoreState::Ok && !discard_old;
  const uint64_t generation = have_old ? old_meta.generation : 0;
  if (change.expect_generation != generation) {
    return ApplyResult::Conflict;
  }

  // What the next generation holds.
  std::optional<std::string> config = change.config;
  std::optional<std::string> models = change.models;
  std::vector<std::string> kept_faces;
  UniqueFd old_faces;
  if (have_old) {
    if (!config) {
      config = readOwned(old_dir.get(), kConfigFile, root.owner, kMaxStoreConfigBytes);
    }
    if (!models) {
      models = readOwned(old_dir.get(), kModelsFile, root.owner, kMaxModelsYamlBytes);
    }
    old_faces.reset(openDirAt(old_dir.get(), kFacesDir, /*create=*/false, 0750, root.owner));
    std::vector<std::string> names;
    if (old_faces.ok() && !listFaces(old_faces.get(), names)) {
      return ApplyResult::StorageError;
    }
    for (const std::string& name : names) {
      if (removed.count(name) == 0 && added.count(name) == 0) {
        kept_faces.push_back(name);
      }
    }
  }
  if (!config) {
    return ApplyResult::BadInput;
  }
  const std::optional<BiopassConfig> parsed_config = parseConfig(*config);
  const std::optional<UserModels> parsed_models = UserModels::parse(models.value_or(""));
  if (!parsed_config || !parsed_models || !modelsResolve(*parsed_config, *parsed_models) ||
      kept_faces.size() + added.size() > kMaxFaces) {
    return ApplyResult::BadInput;
  }

  // Build the new directory next to the live one.
  const std::string uid_name = std::to_string(user.uid);
  const std::string new_name = "." + uid_name + ".new";
  if (!removeTree(users.get(), new_name)) {
    return ApplyResult::StorageError;
  }
  const auto fail = [&] {
    removeTree(users.get(), new_name);
    return ApplyResult::StorageError;
  };
  UniqueFd new_dir(makeDir(users.get(), new_name, root.owner, user.uid));
  if (!new_dir.ok()) {
    return fail();
  }
  UniqueFd new_faces(makeDir(new_dir.get(), kFacesDir, root.owner, user.uid));
  if (!new_faces.ok()) {
    return fail();
  }
  for (const std::string& name : kept_faces) {
    // Check the old file before linking it: it must be a file of ours.
    UniqueFd face(
        openOwnedFile(old_faces.get(), name, root.owner, kNoGroupOtherWrite, kMaxFaceBytes));
    if (!face.ok() ||
        linkat(old_faces.get(), name.c_str(), new_faces.get(), name.c_str(), 0) != 0) {
      return fail();
    }
  }
  for (const auto& [name, bytes] : change.add_faces) {
    if (!writeNew(new_faces.get(), name, bytes, root.owner, user.uid)) {
      return fail();
    }
  }
  StoreMeta meta;
  meta.uid = user.uid;
  meta.username = user.username;
  meta.generation = generation + 1;
  if (!writeNew(new_dir.get(), kConfigFile, *config, root.owner, user.uid) ||
      (models && !models->empty() &&
       !writeNew(new_dir.get(), kModelsFile, *models, root.owner, user.uid)) ||
      !writeNew(new_dir.get(), kMetaFile, emitMeta(meta), root.owner, user.uid) ||
      fsync(new_faces.get()) != 0 || fsync(new_dir.get()) != 0) {
    return fail();
  }

  // Swap it in. With a live directory the two names are exchanged in one
  // step, so a reader never finds the uid missing.
  if (state == StoreState::Absent) {
    if (renameat(users.get(), new_name.c_str(), users.get(), uid_name.c_str()) != 0) {
      return fail();
    }
  } else {
    if (syscall(SYS_renameat2, users.get(), new_name.c_str(), users.get(), uid_name.c_str(),
                RENAME_EXCHANGE) != 0) {
      return fail();
    }
    // new_name now holds the previous generation.
    removeTree(users.get(), new_name);
  }
  fsync(users.get());
  return ApplyResult::Ok;
}

ApplyResult resetUserStore(const StoreRoot& root, uid_t uid) {
  UniqueFd users(openUsersDir(root, /*create=*/false));
  if (!users.ok()) {
    return errno == ENOENT  ? ApplyResult::Ok
           : errno == EPERM ? ApplyResult::Unsafe
                            : ApplyResult::StorageError;
  }
  UniqueFd lock(openat(users.get(), ".lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600));
  if (!lock.ok() || flock(lock.get(), LOCK_EX) != 0) {
    return ApplyResult::StorageError;
  }
  if (!removeTree(users.get(), std::to_string(uid))) {
    return ApplyResult::StorageError;
  }
  fsync(users.get());
  return ApplyResult::Ok;
}

std::vector<uid_t> listStoreUids(const StoreRoot& root) {
  std::vector<uid_t> uids;
  UniqueFd users(openUsersDir(root, /*create=*/false));
  if (!users.ok()) {
    return uids;
  }
  const int dup_fd = dup(users.get());
  DIR* d = dup_fd >= 0 ? fdopendir(dup_fd) : nullptr;
  if (d == nullptr) {
    if (dup_fd >= 0) {
      close(dup_fd);
    }
    return uids;
  }
  while (const struct dirent* entry = readdir(d)) {
    const std::string name = entry->d_name;
    if (name.empty() || name.size() > 10 || name[0] == '0' ||
        name.find_first_not_of("0123456789") != std::string::npos) {
      continue;
    }
    uids.push_back(static_cast<uid_t>(std::stoull(name)));
  }
  closedir(d);
  std::sort(uids.begin(), uids.end());
  return uids;
}

}  // namespace biopass
