#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tpm_seal.h"

namespace biopass {

// TPM 1.2 strategy, through tcsd and trousers (libtspi.so.1, loaded at run time).
// Built without the libtspi headers, or run without libtspi.so.1, openDevice()
// returns null and TpmSeal has no TPM 1.2 fallback. The payload is the
// TPM_SEALED_DATA blob TPM_Seal returns.
class Tpm12Seal final : public TpmSealStrategy {
 public:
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

// TPM 1.2 can't validate the structure without unsealing, so this only bounds the size.
bool tpm12PayloadValid(const std::vector<uint8_t>& payload);

}  // namespace biopass
