#include "user_store.h"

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

bool listFaces(int dir, std::vector<std::string>& out) {
  out.clear();
  bool too_many = false;
  const bool listed = forEachDirEntry(dir, [&](const std::string& name) {
    if (!isFaceName(name)) {
      return true;
    }
    too_many = out.size() == kMaxFaces;
    if (!too_many) {
      out.push_back(name);
    }
    return !too_many;
  });
  if (!listed || too_many) {
    out.clear();
    return false;
  }
  std::sort(out.begin(), out.end());
  return true;
}

// Never follows a symlink.
bool removeTree(int parent, const std::string& name, int depth = 2) {
  if (unlinkat(parent, name.c_str(), 0) == 0 || errno == ENOENT) {
    return true;
  }
  UniqueFd dir(openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (!dir.ok()) {
    return false;
  }
  std::vector<std::string> entries;
  if (!forEachDirEntry(dir.get(), [&](const std::string& child) {
        entries.push_back(child);
        return true;
      })) {
    return false;
  }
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

int openUsersDir(const StoreRoot& root, bool create) {
  UniqueFd base(openOwnedPath(root.base, root.rel, root.owner, create ? 1 : 0, 0755));
  if (!base.ok()) {
    return -1;
  }
  return openDirAt(base.get(), "users", create, 0711, root.owner);
}

// <root>/users for passing through to one user's dir. It is 0711, so a helper
// run as the user (a lock screen) may search it but not read it. Opened with
// O_PATH. Root tools that list, lock or fsync it use openUsersDir().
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

// One writer at a time for the whole users dir. Released when the fd closes.
int lockUsers(int users) {
  UniqueFd lock(openat(users, ".lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600));
  if (!lock.ok() || flock(lock.get(), LOCK_EX) != 0) {
    return -1;
  }
  return lock.release();
}

bool modelsResolve(const BiopassConfig& config, const UserModels& models) {
  for (const std::string* id : faceModelIds(config.methods.face)) {
    if (!id->empty() && !models.resolve(*id)) {
      return false;
    }
  }
  return true;
}

// The face names a change adds and removes.
struct FaceEdits {
  std::set<std::string> added;
  std::set<std::string> removed;
};

// Nothing when the request itself is malformed, whatever the store holds.
std::optional<FaceEdits> checkChange(const StoreUser& user, const StoreChange& change) {
  FaceEdits edits;
  for (const auto& [name, bytes] : change.add_faces) {
    if (!isFaceName(name) || bytes.empty() || bytes.size() > kMaxFaceBytes ||
        !edits.added.insert(name).second) {
      return std::nullopt;
    }
  }
  edits.removed.insert(change.remove_faces.begin(), change.remove_faces.end());
  for (const std::string& name : edits.removed) {
    if (!isFaceName(name) || edits.added.count(name) != 0) {
      return std::nullopt;
    }
  }
  if (user.username.empty() || (change.config && change.config->size() > kMaxStoreConfigBytes) ||
      (change.models && change.models->size() > kMaxModelsYamlBytes)) {
    return std::nullopt;
  }
  return edits;
}

// What the next store holds besides the added faces.
struct NewContent {
  std::string config;
  std::optional<std::string> models;
  // Faces carried over from the old store, and the directory they are in.
  std::vector<std::string> kept_faces;
  UniqueFd old_faces;
};

// Fills in what the change leaves out from the old store (old_dir, or -1 for
// none), then checks the result as a whole.
ApplyResult mergeWithOld(int old_dir, uid_t owner, const StoreChange& change,
                         const FaceEdits& edits, NewContent& out) {
  std::optional<std::string> config = change.config;
  out.models = change.models;
  if (old_dir >= 0) {
    if (!config) {
      config = readOwned(old_dir, kConfigFile, owner, kMaxStoreConfigBytes);
    }
    if (!out.models) {
      out.models = readOwned(old_dir, kModelsFile, owner, kMaxModelsYamlBytes);
    }
    out.old_faces.reset(openDirAt(old_dir, kFacesDir, /*create=*/false, 0750, owner));
    std::vector<std::string> names;
    if (out.old_faces.ok() && !listFaces(out.old_faces.get(), names)) {
      return ApplyResult::StorageError;
    }
    for (const std::string& name : names) {
      if (edits.removed.count(name) == 0 && edits.added.count(name) == 0) {
        out.kept_faces.push_back(name);
      }
    }
  }
  if (!config) {
    return ApplyResult::BadInput;
  }
  const std::optional<BiopassConfig> parsed_config = parseConfig(*config);
  const std::optional<UserModels> parsed_models = UserModels::parse(out.models.value_or(""));
  if (!parsed_config || !parsed_models || !modelsResolve(*parsed_config, *parsed_models) ||
      out.kept_faces.size() + edits.added.size() > kMaxFaces) {
    return ApplyResult::BadInput;
  }
  out.config = std::move(*config);
  return ApplyResult::Ok;
}

// Writes the whole next store as users/<name>. The caller removes it on failure.
bool writeNewStore(int users, const std::string& name, uid_t owner, const StoreMeta& meta,
                   const NewContent& content,
                   const std::vector<std::pair<std::string, std::string>>& add_faces) {
  UniqueFd new_dir(makeDir(users, name, owner, meta.uid));
  if (!new_dir.ok()) {
    return false;
  }
  UniqueFd new_faces(makeDir(new_dir.get(), kFacesDir, owner, meta.uid));
  if (!new_faces.ok()) {
    return false;
  }
  for (const std::string& face_name : content.kept_faces) {
    // Check the old file before linking it: it must be a file of ours.
    UniqueFd face(openOwnedFile(content.old_faces.get(), face_name, owner, kNoGroupOtherWrite,
                                kMaxFaceBytes));
    if (!face.ok() || linkat(content.old_faces.get(), face_name.c_str(), new_faces.get(),
                             face_name.c_str(), 0) != 0) {
      return false;
    }
  }
  for (const auto& [face_name, bytes] : add_faces) {
    if (!writeNew(new_faces.get(), face_name, bytes, owner, meta.uid)) {
      return false;
    }
  }
  return writeNew(new_dir.get(), kConfigFile, content.config, owner, meta.uid) &&
         (!content.models || content.models->empty() ||
          writeNew(new_dir.get(), kModelsFile, *content.models, owner, meta.uid)) &&
         writeNew(new_dir.get(), kMetaFile, emitMeta(meta), owner, meta.uid) &&
         fsync(new_faces.get()) == 0 && fsync(new_dir.get()) == 0;
}

// Puts users/<new_name> in place of users/<uid_name>. An exchange keeps the
// uid present for readers; the old store is then deleted.
bool swapIn(int users, const std::string& new_name, const std::string& uid_name, bool exists) {
  if (!exists) {
    return renameat(users, new_name.c_str(), users, uid_name.c_str()) == 0;
  }
  if (syscall(SYS_renameat2, users, new_name.c_str(), users, uid_name.c_str(), RENAME_EXCHANGE) !=
      0) {
    return false;
  }
  removeTree(users, new_name);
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
  const std::optional<FaceEdits> edits = checkChange(user, change);
  if (!edits) {
    return ApplyResult::BadInput;
  }

  UniqueFd users(openUsersDir(root, /*create=*/true));
  if (!users.ok()) {
    return errno == EPERM ? ApplyResult::Unsafe : ApplyResult::StorageError;
  }
  const UniqueFd lock(lockUsers(users.get()));
  if (!lock.ok()) {
    return ApplyResult::StorageError;
  }

  UniqueFd old_dir;
  StoreMeta old_meta;
  StoreState state = openUserDirAt(users.get(), root.owner, user.uid, old_dir, old_meta);
  if (state == StoreState::Unsafe) {
    return ApplyResult::Unsafe;
  }
  // Another account's store (a reused uid) or one that can't be read is only
  // replaced on request. So is the account's own store when it asks for that
  // (a lost ACL entry leaves it unable to read its data).
  const bool stale =
      state == StoreState::Error || (state == StoreState::Ok && old_meta.username != user.username);
  if (stale && !change.replace_stale) {
    return ApplyResult::StaleOwner;
  }
  const bool have_old = state == StoreState::Ok && !change.replace_stale;
  const uint64_t generation = have_old ? old_meta.generation : 0;
  if (change.expect_generation != generation) {
    return ApplyResult::Conflict;
  }

  NewContent content;
  const ApplyResult merged =
      mergeWithOld(have_old ? old_dir.get() : -1, root.owner, change, *edits, content);
  if (merged != ApplyResult::Ok) {
    return merged;
  }

  const std::string uid_name = std::to_string(user.uid);
  const std::string new_name = "." + uid_name + ".new";
  if (!removeTree(users.get(), new_name)) {
    return ApplyResult::StorageError;
  }
  StoreMeta meta;
  meta.uid = user.uid;
  meta.username = user.username;
  meta.generation = generation + 1;
  if (!writeNewStore(users.get(), new_name, root.owner, meta, content, change.add_faces) ||
      !swapIn(users.get(), new_name, uid_name, /*exists=*/state != StoreState::Absent)) {
    removeTree(users.get(), new_name);
    return ApplyResult::StorageError;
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
  const UniqueFd lock(lockUsers(users.get()));
  if (!lock.ok()) {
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
  forEachDirEntry(users.get(), [&](const std::string& name) {
    if (!name.empty() && name.size() <= 10 && name[0] != '0' &&
        name.find_first_not_of("0123456789") == std::string::npos) {
      uids.push_back(static_cast<uid_t>(std::stoull(name)));
    }
    return true;
  });
  std::sort(uids.begin(), uids.end());
  return uids;
}

}  // namespace biopass
