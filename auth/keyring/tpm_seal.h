#pragma once

#include <tss2/tss2_tcti.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "sealed_file.h"
#include "secret_buffer.h"

namespace biopass {

enum class TpmStatus {
  Ok,
  NoTpm,           // no TPM this build can drive
  OwnerAuthSet,    // the owner hierarchy has a password: unsupported
  PcrUnsupported,  // this backend cannot bind the seal to PCR 7
  PolicyFailed,    // PCR 7 changed since the password was saved
  LoadFailed,      // the TPM no longer accepts the blob (cleared, other TPM)
  Error,
};

// One TPM implementation: the strategy. TpmSeal owns exactly one of these,
// picked in order of preference, and everything else names only TpmSeal.
class TpmSealStrategy {
 public:
  virtual ~TpmSealStrategy() = default;

  virtual TpmBackend backend() const = 0;

  // Seals `secret` (1..kMaxSecretLen bytes), bound to the current PCR 7 when
  // `pcr_bound`, and checks that it unseals again. The payload encoding is the
  // backend's own; an empty payload means failure.
  virtual TpmStatus seal(const SecretBuffer& secret, bool pcr_bound,
                         std::vector<uint8_t>& payload) = 0;

  // Unseals a payload this backend made for a blob bound as `pcr_bound`.
  virtual TpmStatus unseal(const std::vector<uint8_t>& payload, bool pcr_bound,
                           SecretBuffer& out) = 0;

  // The step and result code of the last failure, for the tool's message on
  // stderr. Empty when the backend has nothing to add. Not user-facing: the
  // app shows its own text for each exit code.
  virtual std::string lastErrorDetail() const { return std::string(); }
};

// Seals and unseals the saved login password with the best TPM this computer
// has: TPM 2.0 (/dev/tpmrm0) first, then TPM 1.2 (through tcsd, when built
// with trousers). A blob seals and unseals on the same backend, so a password
// saved on one kind of TPM is refused, not misread, on the other.
class TpmSeal {
 public:
  // Null when this computer has no TPM either backend can drive.
  static std::unique_ptr<TpmSeal> openDevice();

  // TPM 2.0 on `init`/`conf` (Tss2_Tcti_Swtpm_Init in tests,
  // Tss2_Tcti_Device_Init in production). Null when it can't be opened.
  static std::unique_ptr<TpmSeal> openTpm2Tcti(TSS2_TCTI_INIT_FUNC init, const char* conf);

  ~TpmSeal();
  TpmSeal(const TpmSeal&) = delete;
  TpmSeal& operator=(const TpmSeal&) = delete;

  TpmBackend backend() const;

  // Seals `secret` for `uid` into `out`.
  TpmStatus seal(const SecretBuffer& secret, bool pcr7, uint32_t uid, SealedBlob& out);

  // Unseals `blob` into `out`.
  TpmStatus unseal(const SealedBlob& blob, SecretBuffer& out);

  // See TpmSealStrategy::lastErrorDetail().
  std::string lastErrorDetail() const;

 private:
  explicit TpmSeal(std::unique_ptr<TpmSealStrategy> strategy);

  std::unique_ptr<TpmSealStrategy> strategy_;
};

// True when `payload` is exactly what `backend` writes for a blob bound as
// `pcr7`. The stored file is checked with this before anything trusts it.
bool tpmPayloadValid(TpmBackend backend, bool pcr7, const std::vector<uint8_t>& payload);

}  // namespace biopass
