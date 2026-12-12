// biopass-keyring: saves or forgets the user's login password for keyring
// unlock (docs/Keyring.md). seal and forget run only as
// `pkexec biopass-keyring <cmd>` from the Biopass app; the polkit action
// (com.ticklab.biopass.policy) asks the user to authenticate as themselves.
// update runs only from the PAM module, as root without pkexec.
//
//   seal [--pcr7]  password on stdin: verify against /etc/shadow, TPM-seal,
//                  store /var/lib/biopass/keyring/<uid>.sealed, and
//                  <uid>.mode saying whether it is bound to PCR 7
//   forget         delete both files
//   update USER    new password on stdin, from pam_sm_chauthtok (pam.cc)
//                  right after a password change: if USER has a saved
//                  password, verify and seal the new one the same way, keeping
//                  its PCR 7 binding
//
// For seal and forget the user is always the one who ran pkexec
// (PKEXEC_UID), never an argument.
// Exit codes: keyring_exit.h.

#include <errno.h>
#include <poll.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "keyring_exit.h"
#include "pkexec_uid.h"
#include "sealed_file.h"
#include "sealed_store.h"
#include "secret_buffer.h"
#include "shadow_check.h"
#include "tpm_seal.h"

namespace {

using biopass::KeyringExit;

constexpr auto kStdinTimeout = std::chrono::seconds(30);
// Slows password guessing: nothing like pam_faillock guards this path.
constexpr auto kWrongPasswordDelay = std::chrono::seconds(2);

int fail(KeyringExit code, const char* message) {
  std::fprintf(stderr, "biopass-keyring: %s\n", message);
  return biopass::keyringExitCode(code);
}

std::optional<std::string> usernameFor(uid_t uid) {
  std::vector<char> buf(16384);
  struct passwd pw{};
  struct passwd* result = nullptr;
  if (getpwuid_r(uid, &pw, buf.data(), buf.size(), &result) != 0 || result == nullptr ||
      pw.pw_name == nullptr || pw.pw_name[0] == '\0') {
    return std::nullopt;
  }
  return std::string(pw.pw_name);
}

std::optional<uid_t> uidFor(const std::string& username) {
  std::vector<char> buf(16384);
  struct passwd pw{};
  struct passwd* result = nullptr;
  if (username.empty() || getpwnam_r(username.c_str(), &pw, buf.data(), buf.size(), &result) != 0 ||
      result == nullptr) {
    return std::nullopt;
  }
  return pw.pw_uid;
}

// Reads stdin to EOF into `out`. False when it is empty, longer than
// kMaxSecretLen, holds a NUL, or doesn't end within kStdinTimeout.
bool readPassword(biopass::SecretBuffer& out) {
  const auto deadline = std::chrono::steady_clock::now() + kStdinTimeout;
  uint8_t chunk[biopass::kMaxSecretLen + 1];
  size_t got = 0;
  bool ok = false;
  for (;;) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0) {
      break;
    }
    struct pollfd pfd = {STDIN_FILENO, POLLIN, 0};
    const int ready = poll(&pfd, 1, static_cast<int>(left.count()));
    if (ready < 0 && errno == EINTR) {
      continue;
    }
    if (ready <= 0) {
      break;
    }
    const ssize_t n = read(STDIN_FILENO, chunk + got, sizeof(chunk) - got);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n < 0) {
      break;
    }
    if (n == 0) {
      ok = got > 0 && got <= biopass::kMaxSecretLen;
      break;
    }
    got += static_cast<size_t>(n);
    if (got > biopass::kMaxSecretLen) {
      break;  // too long
    }
  }
  ok = ok && out.assign(chunk, got) && out.isCString();
  explicit_bzero(chunk, sizeof(chunk));
  if (!ok) {
    out.clear();
  }
  return ok;
}

// Verifies `password` against /etc/shadow, TPM-seals it and stores it for
// `uid`, replacing any saved one.
int sealPassword(uid_t uid, const std::string& username, biopass::SecretBuffer& password,
                 bool pcr7) {
  switch (biopass::verifyLocalPassword(username, password.c_str())) {
    case biopass::PasswordCheck::Match:
      break;
    case biopass::PasswordCheck::Mismatch:
      return fail(KeyringExit::WrongPassword, "wrong password");
    case biopass::PasswordCheck::NoLocalAccount:
    case biopass::PasswordCheck::Locked:
      return fail(KeyringExit::NoLocalAccount, "no local password for this account");
    case biopass::PasswordCheck::Error:
      return fail(KeyringExit::NoLocalAccount, "unsupported password hash");
    case biopass::PasswordCheck::Unreadable:
      return fail(KeyringExit::NoLocalAccount, "cannot read /etc/shadow");
  }

  std::unique_ptr<biopass::TpmSeal> tpm = biopass::TpmSeal::openDevice();
  if (!tpm) {
    return fail(KeyringExit::NoTpm, "no usable TPM (TPM 2.0 at /dev/tpmrm0, or TPM 1.2 via tcsd)");
  }
  biopass::SealedBlob blob;
  switch (tpm->seal(password, pcr7, uid, blob)) {
    case biopass::TpmStatus::Ok:
      break;
    case biopass::TpmStatus::NoTpm:
      return fail(KeyringExit::NoTpm, "no TPM");
    case biopass::TpmStatus::OwnerAuthSet:
      return fail(KeyringExit::OwnerAuthSet, "TPM owner hierarchy has a password");
    case biopass::TpmStatus::PcrUnsupported:
      return fail(KeyringExit::PcrUnsupported, "TPM cannot bind the seal to PCR 7");
    default: {
      // The backend's failing step, when it has one: the app hides stderr, so
      // this is for a run by hand and for support reports.
      const std::string detail = tpm->lastErrorDetail();
      if (!detail.empty()) {
        return fail(KeyringExit::TpmError, ("TPM sealing failed (" + detail + ")").c_str());
      }
      return fail(KeyringExit::TpmError, "TPM sealing failed");
    }
  }
  password.clear();

  const std::vector<uint8_t> data = biopass::serializeSealed(blob);
  if (data.empty()) {
    return fail(KeyringExit::TpmError, "could not encode the sealed password");
  }
  const biopass::SealedStore store;
  // Drop the old mode first: if anything below fails, the app shows the mode
  // as unknown rather than wrong.
  biopass::removeSealedMode(store, uid);
  if (biopass::writeSealed(store, uid, data) != biopass::StoreResult::Ok) {
    return fail(KeyringExit::StorageError, "could not write /var/lib/biopass/keyring");
  }
  // Only for display; the password is already saved, so this can't fail the save.
  biopass::writeSealedMode(store, uid, pcr7);
  return biopass::keyringExitCode(KeyringExit::Ok);
}

int seal(uid_t uid, const std::string& username, bool pcr7) {
  biopass::SecretBuffer password;
  if (!readPassword(password)) {
    return fail(KeyringExit::BadInput, "password must be 1-128 bytes on stdin");
  }
  const int code = sealPassword(uid, username, password, pcr7);
  if (code == biopass::keyringExitCode(KeyringExit::WrongPassword)) {
    std::this_thread::sleep_for(kWrongPasswordDelay);
  }
  return code;
}

// Replaces the saved password of `username`, if any, with the one on stdin.
// Nothing saved is success: there is nothing to keep in sync.
int update(const std::string& username) {
  biopass::SecretBuffer password;
  if (!readPassword(password)) {
    return fail(KeyringExit::BadInput, "password must be 1-128 bytes on stdin");
  }
  const std::optional<uid_t> uid = uidFor(username);
  if (!uid) {
    return fail(KeyringExit::NoLocalAccount, "unknown user");
  }

  std::vector<uint8_t> data;
  switch (biopass::readSealed(biopass::SealedStore{}, *uid, data)) {
    case biopass::StoreResult::Ok:
      break;
    case biopass::StoreResult::NotFound:
      return biopass::keyringExitCode(KeyringExit::Ok);
    default:
      return fail(KeyringExit::StorageError, "could not read /var/lib/biopass/keyring");
  }
  const std::optional<biopass::SealedBlob> saved = biopass::parseSealed(data.data(), data.size());
  if (!saved) {
    return fail(KeyringExit::StorageError, "the saved password is unreadable");
  }
  return sealPassword(*uid, username, password, saved->pcr7);
}

int forget(uid_t uid) {
  const biopass::SealedStore store;
  biopass::removeSealedMode(store, uid);
  switch (biopass::removeSealed(store, uid)) {
    case biopass::StoreResult::Ok:
    case biopass::StoreResult::NotFound:
      return biopass::keyringExitCode(KeyringExit::Ok);
    default:
      return fail(KeyringExit::StorageError, "could not delete the saved password");
  }
}

}  // namespace

int main(int argc, char** argv) {
  // No core dumps or ptrace of a process holding the password.
  prctl(PR_SET_DUMPABLE, 0);
  const struct rlimit no_core = {0, 0};
  setrlimit(RLIMIT_CORE, &no_core);
  umask(077);
  // tpm2-tss logs to stderr by default; the app shows only our own line.
  setenv("TSS2_LOG", "all+NONE", 1);

  static constexpr char kUsage[] = "usage: biopass-keyring seal [--pcr7] | forget | update USER";
  if (argc < 2) {
    return fail(KeyringExit::Usage, kUsage);
  }
  const std::string cmd = argv[1];
  bool pcr7 = false;
  if (cmd == "seal" && argc == 3 && strcmp(argv[2], "--pcr7") == 0) {
    pcr7 = true;
  } else if (cmd == "update" && argc == 3) {
    // Root only, and not through pkexec: pkexec always sets PKEXEC_UID, so a
    // user can't use it to replace someone else's saved password.
    if (getuid() != 0 || geteuid() != 0 || getenv("PKEXEC_UID") != nullptr) {
      return fail(KeyringExit::NotAuthorized, "run by the PAM module only");
    }
    return update(argv[2]);
  } else if (!((cmd == "seal" || cmd == "forget") && argc == 2)) {
    return fail(KeyringExit::Usage, kUsage);
  }

  // Root through pkexec only: pkexec sets PKEXEC_UID itself, and only a
  // process that already is root can fake it.
  if (getuid() != 0 || geteuid() != 0) {
    return fail(KeyringExit::NotAuthorized, "run through pkexec");
  }
  const std::optional<uid_t> uid = biopass::parsePkexecUid(getenv("PKEXEC_UID"));
  if (!uid) {
    return fail(KeyringExit::NotAuthorized, "run through pkexec by a regular user");
  }

  if (cmd == "forget") {
    return forget(*uid);
  }
  const std::optional<std::string> username = usernameFor(*uid);
  if (!username) {
    return fail(KeyringExit::NoLocalAccount, "unknown user");
  }
  return seal(*uid, *username, pcr7);
}
