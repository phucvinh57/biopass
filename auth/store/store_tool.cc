// biopass-store: the only writer of a user's Biopass data under
// /var/lib/biopass/users/<uid> (docs/Data.md). The root helper reads config,
// models and enrolled faces from there and nowhere else, so every change is
// validated here before it is written.
//
//   apply     a change on stdin (core/store_request.h): config, custom
//             models, faces to add and remove
//   reset     delete the user's store
//   import    copy Biopass 1.x data from the user's home into a store that
//             does not exist yet (legacy_import.h)
//   gc        delete stores of accounts that no longer exist (root only)
//
// From the Biopass app these run as `pkexec biopass-store <cmd>`; the polkit
// action asks the user to authenticate as themselves, and the user is always
// the one who ran pkexec (PKEXEC_UID), never an argument. An administrator
// can act for an account with `sudo biopass-store <cmd> --user NAME`.
// Exit codes: store_exit.h.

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

#include "legacy_import.h"
#include "pkexec_uid.h"
#include "store_exit.h"
#include "store_request.h"
#include "user_store.h"

namespace {

using biopass::StoreExit;

constexpr auto kStdinTimeout = std::chrono::seconds(60);

int fail(StoreExit code, const char* message) {
  std::fprintf(stderr, "biopass-store: %s\n", message);
  return biopass::storeExitCode(code);
}

struct Account {
  biopass::StoreUser user;
  std::string home;
};

std::optional<Account> accountFrom(const struct passwd* pw) {
  if (pw == nullptr || pw->pw_name == nullptr || pw->pw_name[0] == '\0' || pw->pw_uid == 0) {
    return std::nullopt;
  }
  Account account;
  account.user.uid = pw->pw_uid;
  account.user.gid = pw->pw_gid;
  account.user.username = pw->pw_name;
  account.home = pw->pw_dir != nullptr ? pw->pw_dir : "";
  return account;
}

std::optional<Account> accountByUid(uid_t uid) {
  std::vector<char> buf(16384);
  struct passwd pw{};
  struct passwd* found = nullptr;
  if (getpwuid_r(uid, &pw, buf.data(), buf.size(), &found) != 0) {
    return std::nullopt;
  }
  return accountFrom(found);
}

std::optional<Account> accountByName(const char* name) {
  std::vector<char> buf(16384);
  struct passwd pw{};
  struct passwd* found = nullptr;
  if (name[0] == '\0' || getpwnam_r(name, &pw, buf.data(), buf.size(), &found) != 0) {
    return std::nullopt;
  }
  return accountFrom(found);
}

int exitFor(biopass::ApplyResult result) {
  switch (result) {
    case biopass::ApplyResult::Ok:
      return biopass::storeExitCode(StoreExit::Ok);
    case biopass::ApplyResult::BadInput:
      return fail(StoreExit::BadInput, "the settings, models or a face were refused");
    case biopass::ApplyResult::Conflict:
      return fail(StoreExit::Conflict, "the saved data changed in the meantime");
    case biopass::ApplyResult::StaleOwner:
      return fail(StoreExit::StaleOwner, "the saved data belongs to another account");
    case biopass::ApplyResult::Unsafe:
      return fail(StoreExit::StoreUnsafe,
                  "/var/lib/biopass/users has unsafe ownership or permissions");
    case biopass::ApplyResult::StorageError:
      break;
  }
  return fail(StoreExit::StorageError, "could not write /var/lib/biopass/users");
}

int apply(const Account& account) {
  biopass::FramedReader in(STDIN_FILENO, biopass::kMaxStoreRequestBytes, kStdinTimeout);
  biopass::StoreChange change;
  if (!biopass::readStoreRequest(in, change)) {
    return fail(StoreExit::BadInput, "malformed request");
  }
  std::string bad;
  if (!biopass::faceImagesDecode(change.add_faces, bad)) {
    return fail(StoreExit::BadInput, "a face image could not be decoded");
  }
  return exitFor(biopass::applyStoreChange(biopass::StoreRoot{}, account.user, change));
}

int reset(const Account& account) {
  return exitFor(biopass::resetUserStore(biopass::StoreRoot{}, account.user.uid));
}

int importLegacy(const Account& account) {
  const biopass::StoreRoot root;
  biopass::UniqueFd dir;
  biopass::StoreMeta meta;
  if (biopass::openUserStoreDir(root, account.user.uid, dir, meta) != biopass::StoreState::Absent) {
    return fail(StoreExit::AlreadyImported,
                "this account already has saved data; nothing was imported");
  }

  biopass::LegacyData legacy;
  switch (biopass::readLegacyData(account.home, account.user.uid, account.user.gid, legacy)) {
    case biopass::LegacyRead::Ok:
      break;
    case biopass::LegacyRead::NoConfig:
      return fail(StoreExit::NothingToImport, "no Biopass 1.x settings in the home directory");
    case biopass::LegacyRead::BadConfig:
      return fail(StoreExit::NothingToImport, "the Biopass 1.x settings are not valid");
    case biopass::LegacyRead::Error:
      return fail(StoreExit::StorageError, "could not read the home directory");
  }

  biopass::StoreChange change;
  change.expect_generation = 0;
  change.config = std::move(legacy.config);
  change.add_faces = std::move(legacy.faces);
  const size_t faces = change.add_faces.size();
  const int code = exitFor(biopass::applyStoreChange(root, account.user, change));
  if (code != biopass::storeExitCode(StoreExit::Ok)) {
    return code;
  }
  std::printf("imported settings and %zu face(s) for %s\n", faces, account.user.username.c_str());
  for (const std::string& warning : legacy.warnings) {
    std::printf("warning: %s\n", warning.c_str());
  }
  return code;
}

// Deletes stores whose uid has no account, or whose account name changed: a
// uid given to a new account must not inherit the old one's faces.
int gc() {
  const biopass::StoreRoot root;
  int code = biopass::storeExitCode(StoreExit::Ok);
  for (const uid_t uid : biopass::listStoreUids(root)) {
    const std::optional<Account> account = accountByUid(uid);
    biopass::UniqueFd dir;
    biopass::StoreMeta meta;
    const biopass::StoreState state = biopass::openUserStoreDir(root, uid, dir, meta);
    if (account && state == biopass::StoreState::Ok && meta.username == account->user.username) {
      continue;
    }
    dir.reset();
    if (biopass::resetUserStore(root, uid) == biopass::ApplyResult::Ok) {
      std::printf("removed saved data of uid %u\n", static_cast<unsigned>(uid));
    } else {
      code = fail(StoreExit::StorageError, "could not remove a stale store");
    }
  }
  return code;
}

}  // namespace

int main(int argc, char** argv) {
  umask(077);
  static constexpr char kUsage[] =
      "usage: biopass-store apply | reset | import [--user NAME]\n"
      "       biopass-store gc";
  if (argc < 2) {
    return fail(StoreExit::Usage, kUsage);
  }
  const std::string cmd = argv[1];
  const bool per_user = cmd == "apply" || cmd == "reset" || cmd == "import";
  const char* named_user = nullptr;
  if (per_user && argc == 4 && strcmp(argv[2], "--user") == 0) {
    named_user = argv[3];
  } else if (!((per_user || cmd == "gc") && argc == 2)) {
    return fail(StoreExit::Usage, kUsage);
  }

  if (getuid() != 0 || geteuid() != 0) {
    return fail(StoreExit::NotAuthorized, "run through pkexec or sudo");
  }
  // Root's supplementary groups must not help while reading as a user.
  if (setgroups(0, nullptr) != 0) {
    return fail(StoreExit::NotAuthorized, "could not drop supplementary groups");
  }

  // pkexec sets PKEXEC_UID itself, and only a process that already is root
  // can fake it. Through pkexec the account is the caller's own, always.
  const char* pkexec_uid = getenv("PKEXEC_UID");
  if (cmd == "gc") {
    if (pkexec_uid != nullptr) {
      return fail(StoreExit::NotAuthorized, "gc does not run through pkexec");
    }
    return gc();
  }

  std::optional<Account> account;
  if (pkexec_uid != nullptr) {
    if (named_user != nullptr) {
      return fail(StoreExit::NotAuthorized, "--user is for administrators (sudo), not pkexec");
    }
    const std::optional<uid_t> uid = biopass::parsePkexecUid(pkexec_uid);
    if (!uid) {
      return fail(StoreExit::NotAuthorized, "run through pkexec by a regular user");
    }
    account = accountByUid(*uid);
  } else {
    if (named_user == nullptr) {
      return fail(StoreExit::Usage, "as root, name the account with --user NAME");
    }
    account = accountByName(named_user);
  }
  if (!account) {
    return fail(StoreExit::UnknownUser, "unknown user");
  }

  if (cmd == "apply") {
    return apply(*account);
  }
  if (cmd == "reset") {
    return reset(*account);
  }
  return importLegacy(*account);
}
