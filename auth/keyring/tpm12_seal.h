#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tpm_seal.h"

namespace biopass {

// The TPM 1.2 strategy. TPM 1.2 has no kernel resource manager, so this talks
// to the tcsd daemon through trousers (libtspi). Without that library at build
// time openDevice() returns null and TpmSeal has no TPM 1.2 fallback. Its
// payload in the sealed file is the TPM_SEALED_DATA blob TPM_Seal returns.
class Tpm12Seal final : public TpmSealStrategy {
 public:
  // Null when libtspi is not built in, tcsd is not running, or the storage root
  // key cannot be loaded (no TPM 1.2, or the TPM is cleared).
  static std::unique_ptr<Tpm12Seal> openDevice();

  ~Tpm12Seal() override;
  Tpm12Seal(const Tpm12Seal&) = delete;
  Tpm12Seal& operator=(const Tpm12Seal&) = delete;

  TpmBackend backend() const override { return TpmBackend::Tpm12; }
  TpmStatus seal(const SecretBuffer& secret, bool pcr_bound,
                 std::vector<uint8_t>& payload) override;
  TpmStatus unseal(const std::vector<uint8_t>& payload, bool pcr_bound, SecretBuffer& out) override;
  std::string lastErrorDetail() const override;

 private:
  struct Impl;

  explicit Tpm12Seal(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
  std::string detail_;
};

// True when `payload` could be a TPM_SEALED_DATA blob this backend wrote. TPM
// 1.2 cannot validate the structure without unsealing it, so this only bounds
// the size.
bool tpm12PayloadValid(const std::vector<uint8_t>& payload);

}  // namespace biopass
