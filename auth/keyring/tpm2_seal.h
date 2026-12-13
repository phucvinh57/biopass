#pragma once

#include <tss2/tss2_esys.h>
#include <tss2/tss2_tcti.h>
#include <tss2/tss2_tpm2_types.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "tpm_seal.h"

namespace biopass {

// The TPM 2.0 strategy: an ESYS context on one TCTI. Its payload in the
// sealed file is a marshalled TPM2B_PUBLIC then TPM2B_PRIVATE.
class Tpm2Seal final : public TpmSealStrategy {
 public:
  // The kernel resource manager, /dev/tpmrm0. Null if there is none.
  static std::unique_ptr<Tpm2Seal> openDevice();
  // `init` is a TCTI init function and `conf` its config string.
  static std::unique_ptr<Tpm2Seal> openTcti(TSS2_TCTI_INIT_FUNC init, const char* conf);

  ~Tpm2Seal() override;
  Tpm2Seal(const Tpm2Seal&) = delete;
  Tpm2Seal& operator=(const Tpm2Seal&) = delete;

  TpmBackend backend() const override { return TpmBackend::Tpm20; }
  TpmStatus seal(const SecretBuffer& secret, bool pcr_bound,
                 std::vector<uint8_t>& payload) override;
  TpmStatus unseal(const std::vector<uint8_t>& payload, bool pcr_bound, SecretBuffer& out) override;

 private:
  Tpm2Seal(TSS2_TCTI_CONTEXT* tcti, ESYS_CONTEXT* esys) : tcti_(tcti), esys_(esys) {}

  TSS2_TCTI_CONTEXT* tcti_;
  ESYS_CONTEXT* esys_;
};

// The public area of a sealed password. Unbound objects unseal with an empty
// auth value. Bound ones unseal only through `policy` (PolicyPCR on PCR 7).
TPM2B_PUBLIC sealedObjectTemplate(const TPM2B_DIGEST* policy);

// True when `pub` is exactly what sealedObjectTemplate() makes, bound or not
// as `pcr7` says (the policy digest itself is checked by the TPM).
bool sealedPublicMatches(const TPM2B_PUBLIC& pub, bool pcr7);

// The sealed file payload for a TPM 2.0 blob. Empty when `pub` is not what
// sealedObjectTemplate() makes.
std::vector<uint8_t> marshalTpm2Payload(const TPM2B_PUBLIC& pub, bool pcr7,
                                        const TPM2B_PRIVATE& priv);

// nullopt when `payload` is not a well-formed TPM 2.0 payload bound as `pcr7`.
std::optional<std::pair<TPM2B_PUBLIC, TPM2B_PRIVATE>> unmarshalTpm2Payload(const uint8_t* data,
                                                                           size_t size, bool pcr7);

}  // namespace biopass
