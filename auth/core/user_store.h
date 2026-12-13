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
// Only biopass-store writes here, replacing the whole <uid> directory at
// once, so a reader that opened it sees one generation.

inline constexpr int kStoreSchemaVersion = 1;
inline constexpr size_t kMaxStoreConfigBytes = 1 << 20;
inline constexpr size_t kMaxFaces = 64;
inline constexpr size_t kMaxFaceBytes = 32u << 20;

struct StoreMeta {
  uid_t uid = 0;
  std::string username;
  // Counts saves; biopass-store refuses a change made against an older one.
  uint64_t generation = 0;
};

enum class StoreState {
  Ok,
  Absent,
  Unsafe,
  Error,
};

// The caller compares meta.username with the passwd entry, since a uid can be
// given to a new account after the old one is deleted.
StoreState openUserStoreDir(const StoreRoot& root, uid_t uid, UniqueFd& dir, StoreMeta& meta);

bool isFaceName(const std::string& name);

class UserStore {
 public:
  static std::optional<UserStore> open(const std::string& username, const StoreRoot& root = {});

  UserStore(UserStore&&) = default;
  UserStore& operator=(UserStore&&) = default;

  const StoreMeta& meta() const { return meta_; }

  std::optional<std::string> readFile(const std::string& name, size_t max_bytes) const;

  // A store with more than kMaxFaces is treated as having none.
  std::vector<std::string> faceNames() const;
  std::optional<std::string> readFace(const std::string& name) const;

 private:
  UserStore(UniqueFd dir, StoreMeta meta, uid_t owner)
      : dir_(std::move(dir)), meta_(std::move(meta)), owner_(owner) {}

  UniqueFd dir_;
  StoreMeta meta_;
  uid_t owner_;
};

struct StoreUser {
  uid_t uid = 0;
  gid_t gid = 0;
  std::string username;
};

struct StoreChange {
  // 0 for a store that does not exist yet.
  uint64_t expect_generation = 0;
  std::optional<std::string> config;
  std::optional<std::string> models;
  std::vector<std::pair<std::string, std::string>> add_faces;
  std::vector<std::string> remove_faces;
  // Replaces a store written for another account name (a reused uid).
  bool replace_stale = false;
};

enum class ApplyResult {
  Ok,
  BadInput,
  Conflict,    // the store changed since expect_generation
  StaleOwner,  // the store was written for another account name
  Unsafe,
  StorageError,
};

ApplyResult applyStoreChange(const StoreRoot& root, const StoreUser& user,
                             const StoreChange& change);

ApplyResult resetUserStore(const StoreRoot& root, uid_t uid);

std::vector<uid_t> listStoreUids(const StoreRoot& root);

}  // namespace biopass
