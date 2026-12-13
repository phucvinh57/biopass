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

class TpmSealStrategy {
 public:
  virtual ~TpmSealStrategy() = default;

  virtual TpmBackend backend() const = 0;

  // Seals `secret` (1..kMaxSecretLen bytes), bound to the current PCR 7 when `pcr_bound`,
  // and checks that it unseals again. An empty payload means failure.
  virtual TpmStatus seal(const SecretBuffer& secret, bool pcr_bound,
                         std::vector<uint8_t>& payload) = 0;

  virtual TpmStatus unseal(const std::vector<uint8_t>& payload, bool pcr_bound,
                           SecretBuffer& out) = 0;

  // Last failure's step and result code for stderr. Not user-facing: the app shows its own
  // text per exit code.
  virtual std::string lastErrorDetail() const { return std::string(); }
};

// Uses the best TPM available: TPM 2.0 first, then TPM 1.2. A blob only unseals on the
// backend that sealed it, so a password saved on one kind is refused, not misread, on the other.
class TpmSeal {
 public:
  static std::unique_ptr<TpmSeal> openDevice();

  // TPM 2.0 on `init`/`conf` (Tss2_Tcti_Swtpm_Init in tests, Tss2_Tcti_Device_Init in production).
  static std::unique_ptr<TpmSeal> openTpm2Tcti(TSS2_TCTI_INIT_FUNC init, const char* conf);

  ~TpmSeal();
  TpmSeal(const TpmSeal&) = delete;
  TpmSeal& operator=(const TpmSeal&) = delete;

  TpmBackend backend() const;

  TpmStatus seal(const SecretBuffer& secret, bool pcr7, uint32_t uid, SealedBlob& out);

  TpmStatus unseal(const SealedBlob& blob, SecretBuffer& out);

  std::string lastErrorDetail() const;

 private:
  explicit TpmSeal(std::unique_ptr<TpmSealStrategy> strategy);

  std::unique_ptr<TpmSealStrategy> strategy_;
};

// The stored file is checked with this before anything trusts it.
bool tpmPayloadValid(TpmBackend backend, bool pcr7, const std::vector<uint8_t>& payload);

}  // namespace biopass
