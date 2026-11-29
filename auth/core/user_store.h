#pragma once

#include <sys/types.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "model_store.h"
#include "secure_dir.h"

namespace biopass {

// A user's Biopass data, outside $HOME so that only root can change it:
//
//   <root>/users/               0711 owner
//   <root>/users/<uid>/         0750 owner, ACL: the user may read (no group)
//     meta.yaml                 0640  schema_version, uid, username, generation
//     config.yaml               0640  what parseConfig() reads
//     models.yaml               0640  custom models (core/user_models.h)
//     faces/<name>              0750 dir, 0640 files: enrolled face images
//
// The group lets the user (and the app) read their own data; nobody but the
// owner can write it. Only biopass-store writes here, replacing the whole
// <uid> directory at once, so a reader that opened it sees one generation.

inline constexpr int kStoreSchemaVersion = 1;
inline constexpr size_t kMaxStoreConfigBytes = 1 << 20;
inline constexpr size_t kMaxFaces = 64;
// Same bound as kMaxImageFileBytes (face/image_io.h).
inline constexpr size_t kMaxFaceBytes = 32u << 20;

struct StoreMeta {
  uid_t uid = 0;
  std::string username;
  // Counts saves; biopass-store refuses a change made against an older one.
  uint64_t generation = 0;
};

enum class StoreState {
  Ok,
  Absent,  // no directory for this uid
  Unsafe,  // wrong owner, group/other writable or a symlink somewhere
  Error,   // unreadable or malformed meta.yaml
};

// Opens <root>/users/<uid> and reads its meta.yaml. `dir` and `meta` are set
// only for Ok. The caller compares meta.username with the passwd entry: a
// uid can be given to a new account after the old one is deleted.
StoreState openUserStoreDir(const StoreRoot& root, uid_t uid, UniqueFd& dir, StoreMeta& meta);

// 1-64 characters of [A-Za-z0-9_.-], not starting with a dot, ending in
// .jpg, .jpeg or .png (hasImageExtension).
bool isFaceName(const std::string& name);

// Read-only view of one user's store, for the helper and the tools.
class UserStore {
 public:
  // nullopt when the user is unknown, has no store, the store fails the
  // ownership checks, or it was written for another account name.
  static std::optional<UserStore> open(const std::string& username, const StoreRoot& root = {});

  UserStore(UserStore&&) = default;
  UserStore& operator=(UserStore&&) = default;

  const StoreMeta& meta() const { return meta_; }

  // A file directly under the store directory. nullopt when missing, unsafe
  // or larger than `max_bytes`.
  std::optional<std::string> readFile(const std::string& name, size_t max_bytes) const;

  // Face image names, sorted. At most kMaxFaces; a store with more is
  // treated as having none.
  std::vector<std::string> faceNames() const;
  std::optional<std::string> readFace(const std::string& name) const;

 private:
  UserStore(UniqueFd dir, StoreMeta meta, uid_t owner)
      : dir_(std::move(dir)), meta_(std::move(meta)), owner_(owner) {}

  UniqueFd dir_;
  StoreMeta meta_;
  uid_t owner_;
};

// The account a store belongs to, from its passwd entry.
struct StoreUser {
  uid_t uid = 0;
  gid_t gid = 0;
  std::string username;
};

// One save. Fields left out keep what the store has.
struct StoreChange {
  // meta.generation the change was made against; 0 for a store that does
  // not exist yet.
  uint64_t expect_generation = 0;
  std::optional<std::string> config;
  std::optional<std::string> models;
  // name -> image bytes. The caller has already checked that each decodes.
  std::vector<std::pair<std::string, std::string>> add_faces;
  std::vector<std::string> remove_faces;
  // Replace a store that belongs to another account name (a reused uid)
  // instead of refusing with StaleOwner.
  bool replace_stale = false;
};

enum class ApplyResult {
  Ok,
  BadInput,    // config, models or a face name is not acceptable
  Conflict,    // the store changed since expect_generation
  StaleOwner,  // the store was written for another account name
  Unsafe,
  StorageError,
};

// Validates `change` and writes the next generation of the user's store:
// builds users/.<uid>.new, then swaps it in with one rename. Nothing is
// written when validation fails. Checks: config passes parseConfig(); models
// passes UserModels::parse(); every model id the config names resolves; face
// names pass isFaceName(), images are 1..kMaxFaceBytes, at most kMaxFaces
// after the change; the resulting store has a config.
ApplyResult applyStoreChange(const StoreRoot& root, const StoreUser& user,
                             const StoreChange& change);

// Deletes the user's store. Ok when there was none.
ApplyResult resetUserStore(const StoreRoot& root, uid_t uid);

// Uids that have a directory under <root>/users.
std::vector<uid_t> listStoreUids(const StoreRoot& root);

}  // namespace biopass
